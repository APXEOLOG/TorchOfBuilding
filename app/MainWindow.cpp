#include "MainWindow.h"
#include "Effects.h"

#include "Editors.h"
#include "HeroEditor.h"
#include "TalentEditor.h"
#include "SlateEditor.h"
#include "PactEditor.h"
#include "FollowerEditor.h"
#include "GameImages.h"
#include "HoverStyle.h"
#include "SkillBoard.h"
#include "ShareCode.h"
#include "DummyPage.h"
#include "UpgradesPage.h"
#include "DefenceGlance.h"
#include "GameLog.h"

#include "tob/ModParser.h"
#include "tob/SkillDps.h"
#include "tob/Upgrades.h"

#include <QAction>
#include <QAbstractSpinBox>
#include <QAbstractTextDocumentLayout>
#include <QKeyEvent>
#include <QTextDocument>
#include <QTextEdit>
#include <QApplication>
#include <QCheckBox>
#include <QSignalBlocker>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QGuiApplication>
#include <QCloseEvent>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDoubleSpinBox>
#include <QElapsedTimer>
#include <QFile>
#include <QFileDialog>
#include <QFileInfo>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QKeySequence>
#include <QLineEdit>
#include <QDateTime>
#include <QStandardPaths>
#include <QLabel>
#include <QLocale>
#include <QMessageBox>
#include <QPalette>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QScrollArea>
#include <QSettings>
#include <QStyle>
#include <QStatusBar>
#include <QSplitter>
#include <QTabWidget>
#include <QTableWidget>
#include <QTextBrowser>
#include <QTreeWidget>
#include <QFrame>
#include <QTreeView>
#include <QPainter>
#include <QPainterPath>
#include <QStyledItemDelegate>
#include <QScrollBar>
#include <QSet>
#include <QRegularExpression>
#include <QTimer>
#include <QToolButton>
#include <QMenu>
#include <QFontDatabase>
#include <QToolBar>
#include <QVBoxLayout>

#include <cmath>
#include <limits>
#include <QEvent>
#include <filesystem>
#include <functional>
#include <fstream>
#include <map>
#include <set>

#ifdef Q_OS_WIN
#define NOMINMAX
#include <windows.h>
#include <dwmapi.h>
#endif

using namespace tob;

namespace {

QString html(const std::string& s) { return QString::fromStdString(s).toHtmlEscaped(); }

// 7.941e12 -> "7.941T".
QString shortNumber(double v) {
    static const char* kSuffix[] = {"", "K", "M", "B", "T", "Qa", "Qi"};
    int i = 0;
    double a = std::abs(v);
    while (a >= 1000.0 && i < 6) {
        a /= 1000.0;
        v /= 1000.0;
        ++i;
    }
    return QString::number(v, 'f', i == 0 ? 1 : 3) + kSuffix[i];
}

// Walks up from the executable and the working directory to the repository's data folder.
QString findDataDir() {
    for (QString start : {QCoreApplication::applicationDirPath(), QDir::currentPath()}) {
        QDir dir(start);
        for (int i = 0; i < 8; ++i) {
            if (QFileInfo::exists(dir.filePath("data/json/skills.json"))) return dir.filePath("data");
            if (!dir.cdUp()) break;
        }
    }
    return {};
}

// Where unsaved changes are autosaved: the app's data folder, or TOB_SETTINGS_DIR (dev runs, kept apart from the
// owner's own settings; main.cpp puts QSettings there too).
QString autosavePath() {
    const QString dev = qEnvironmentVariable("TOB_SETTINGS_DIR");
    const QString dir = dev.isEmpty() ? QStandardPaths::writableLocation(QStandardPaths::AppDataLocation) : dev;
    return QDir(dir).filePath("autosave.json");
}

nlohmann::json readJsonFile(const QString& path) {
    std::ifstream in(std::filesystem::path(path.toStdWString()));
    if (!in) throw std::runtime_error("cannot open " + path.toStdString());
    return nlohmann::json::parse(in);
}

// Situational state the engine works out itself; showing it as a toggle would only confuse.
const std::set<std::string> kDerivedFlags = {
    "frostbitten", "frozen", "focus blessing active", "tenacity blessing active", "night feather", "fervor", "blur", "spell aggression",
    "affected by ailments", "cast by spell burst", "consuming demolisher charge", "agility blessing active", "focus blessing at max",
    "agility blessing at max", "tenacity blessing at max", "focus blessing max highest", "agility blessing max highest",
    "tenacity blessing max highest", "agility equals focus blessing", "divine realm active", "outside divine realm",
    "moving while attacking", "throws bombs", "main hand", "off hand", "crimson tide", "marked", "spectral slash mark",
    "enemy at low life or full life", "focus skill in passive slot", "focus skill in active slot",
    "affected by focus", "affected by origin of spirit magus", "only 1 ring equipped",
    "focus blessing consumed recently", "agility blessing consumed recently", "tenacity blessing consumed recently",
    "blank firing", "burning red", "special ammo consumed",   // Divineshot's cycles set them (SkillDps)
    "berserk", "burst skill", "seething spirit", "disarmed",   // Rehan's Berserk cycle and Burst's own pass (SkillDps)
};
const std::set<std::string> kDerivedVars = {
    "stacks", "activated tangles", "ailment types", "ailment types without freeze", "projectile speed", "attack or spell block chance",
    "cooldown recovery speed", "skill effect duration", "sealed mana compensation", "skill effect duration scale",
    "knockback distance", "additional max channeled stacks", "seconds channeling", "excess min channeled stacks", "explosions recently",
    "energy", "energy spent", "remaining energy",   // from character level, gear Energy and support slots
    "life sealed", "mana sealed", "own projectile quantity",
    "heat up stacks", "special ammo consumed",   // Divineshot's Heat Up stacks and Special Ammo passes (SkillDps)
    "rage",   // Rehan's Rage, set in each part of the Berserk cycle (SkillDps)
};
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

QDoubleSpinBox* autoSpin(double value) {
    auto* s = new QDoubleSpinBox;
    s->setRange(-1.0, 1e9);
    s->setDecimals(2);
    s->setSpecialValueText("auto");   // -1: not set, the engine's default applies
    s->setValue(value);
    return s;
}

QDoubleSpinBox* percentSpin(double value) {
    auto* s = new QDoubleSpinBox;
    s->setRange(-1000.0, 1000.0);
    s->setDecimals(1);
    s->setSuffix(" %");
    s->setValue(value);
    return s;
}

// A row of the Sheet or Calcs tree: text, value and the rows under it.
struct TreeNode {
    QString text, value;
    std::vector<TreeNode> kids;
};

constexpr int kValueRole = Qt::UserRole;

// Paints the Sheet and Calcs trees like the in-game character sheet: group names as muted captions beside a thin rule,
// stats as rounded dark rows with the value right-aligned in bold, and their sources as lighter lines beside a guide.
// A row with rows under it, a group caption too, shows a chevron; a click opens it (see makeSheetTree).
class SheetDelegate : public QStyledItemDelegate {
public:
    using QStyledItemDelegate::QStyledItemDelegate;

    static int depth(const QModelIndex& index) {
        int d = 0;
        for (QModelIndex p = index.parent(); p.isValid(); p = p.parent()) ++d;
        return d;
    }

    QSize sizeHint(const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const int d = depth(index);
        const int h = QFontMetrics(option.font).height();
        return {option.rect.width(), d == 0 ? h + 18 : d == 1 ? h + 12 : h + 5};
    }

    void paint(QPainter* p, const QStyleOptionViewItem& option, const QModelIndex& index) const override {
        const int d = depth(index);
        const QPalette& pal = option.palette;
        const QColor text = pal.color(QPalette::Text), window = pal.color(QPalette::Window);
        auto mix = [](const QColor& a, const QColor& b, double t) {
            return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                    a.blueF() + (b.blueF() - a.blueF()) * t);
        };
        const bool hover = option.state & QStyle::State_MouseOver;
        const bool kids = index.model()->hasChildren(index);
        const auto* view = qobject_cast<const QTreeView*>(option.widget);
        const bool open = view && view->isExpanded(index);
        const QString name = index.data(Qt::DisplayRole).toString();
        const QString value = index.data(kValueRole).toString();
        const QRect r = option.rect;
        p->save();
        p->setRenderHint(QPainter::Antialiasing);

        // A chevron (right when closed, down when open) centred on (cx, cy), for rows with rows under them.
        auto chevron = [&](double cx, double cy, const QColor& ink) {
            const double s = 3.5;
            QPainterPath arrow;
            if (open) {
                arrow.moveTo(cx - s, cy - s / 2);
                arrow.lineTo(cx + s, cy - s / 2);
                arrow.lineTo(cx, cy + s / 2 + 1);
            } else {
                arrow.moveTo(cx - s / 2, cy - s);
                arrow.lineTo(cx + s / 2 + 1, cy);
                arrow.lineTo(cx - s / 2, cy + s);
            }
            arrow.closeSubpath();
            p->setPen(Qt::NoPen);
            p->setBrush(ink);
            p->drawPath(arrow);
        };

        if (d == 0) {   // group caption, with a chevron so it reads as one that opens (alpha feedback, 2026-11-01)
            QFont f = option.font;
            f.setBold(true);
            f.setPointSizeF(f.pointSizeF() * 1.05);
            const QFontMetrics fm(f);
            const QRect t = r.adjusted(kids ? 20 : 6, 0, -6, -4);
            const QColor ink = mix(text, window, hover && kids ? 0.2 : 0.42);
            const double y = t.bottom() - fm.height() / 2.0 + 1;
            if (kids) chevron(r.left() + 10, y, ink);
            p->setFont(f);
            p->setPen(ink);
            p->drawText(t, Qt::AlignLeft | Qt::AlignBottom, name);
            p->setPen(QPen(mix(text, window, 0.82), 1));
            p->drawLine(QPointF(t.left() + fm.horizontalAdvance(name) + 10, y), QPointF(t.right(), y));
            p->restore();
            return;
        }

        QFont nameFont = option.font, valueFont = option.font;
        QColor nameInk = text, valueInk = text;
        const int left = r.left() + 8;
        if (d == 1) {   // a stat: a rounded row like the game's
            QColor fill = mix(window, text, 0.07);
            if (hover && kids) fill = mix(fill, pal.color(QPalette::Highlight), 0.18);
            p->setPen(Qt::NoPen);
            p->setBrush(fill);
            p->drawRoundedRect(QRectF(r).adjusted(3, 2, -4, -2), 4, 4);
            valueFont.setBold(true);
        } else {        // a source kind (depth 2) or a single source (deeper): lighter, beside a guide line
            p->setPen(QPen(mix(text, window, 0.8), 1));
            p->drawLine(QPointF(r.left() + 2.5, r.top()), QPointF(r.left() + 2.5, r.bottom() + 1));
            nameInk = valueInk = mix(text, window, d == 2 ? 0.18 : 0.38);
            if (d == 2 && kids) nameFont.setBold(true);
            if (d > 2) {
                nameFont.setPointSizeF(nameFont.pointSizeF() * 0.95);
                valueFont.setPointSizeF(valueFont.pointSizeF() * 0.95);
            }
            if (hover && kids) {
                p->setPen(Qt::NoPen);
                p->setBrush(mix(window, pal.color(QPalette::Highlight), 0.15));
                p->drawRoundedRect(QRectF(r).adjusted(5, 1, -4, -1), 3, 3);
            }
        }
        if (value.startsWith('-')) valueInk = QColor(224, 108, 108);

        if (kids) chevron(left + 4, r.center().y() + 0.5, mix(nameInk, window, 0.3));

        const int textLeft = left + 14, right = r.right() - 12;
        int valueWidth = 0;
        if (!value.isEmpty()) {
            p->setFont(valueFont);
            p->setPen(valueInk);
            valueWidth = QFontMetrics(valueFont).horizontalAdvance(value);
            p->drawText(QRect(right - valueWidth, r.top(), valueWidth + 1, r.height()), Qt::AlignRight | Qt::AlignVCenter, value);
        }
        p->setFont(nameFont);
        p->setPen(nameInk);
        const int room = right - textLeft - (valueWidth ? valueWidth + 12 : 0);
        p->drawText(QRect(textLeft, r.top(), room, r.height()), Qt::AlignLeft | Qt::AlignVCenter,
                    QFontMetrics(nameFont).elidedText(name, Qt::ElideRight, room));
        p->restore();
    }
};

// A tree drawn by SheetDelegate: one column, no header, no selection; a click opens or closes a row. Qt's own branch
// arrows are left out (the delegate draws a chevron in the row).
class SheetTree : public QTreeWidget {
protected:
    void drawBranches(QPainter*, const QRect&, const QModelIndex&) const override {}
};

QTreeWidget* makeSheetTree() {
    auto* tree = new SheetTree;
    tree->setColumnCount(1);
    tree->setHeaderHidden(true);
    tree->setRootIsDecorated(false);
    tree->setIndentation(12);
    tree->setItemDelegate(new SheetDelegate(tree));
    tree->setSelectionMode(QAbstractItemView::NoSelection);
    tree->setFocusPolicy(Qt::NoFocus);
    tree->setMouseTracking(true);
    tree->setFrameShape(QFrame::NoFrame);
    tree->setExpandsOnDoubleClick(false);
    QObject::connect(tree, &QTreeWidget::itemClicked, tree, [](QTreeWidgetItem* item) {
        if (item->childCount() > 0) item->setExpanded(!item->isExpanded());
    });
    return tree;
}

// Refills a tree whose top rows are group captions. Rows the user expanded stay expanded across refills (by
// their path of texts); on the first fill the groups in `openGroups` start open (every group when empty).
void fillTree(QTreeWidget* tree, const std::vector<TreeNode>& groups, const QSet<QString>& openGroups) {
    const bool first = !tree->property("filled").toBool();
    QSet<QString> open;
    std::function<void(const QTreeWidgetItem*, const QString&)> remember = [&](const QTreeWidgetItem* item, const QString& path) {
        if (item->isExpanded()) open.insert(path);
        for (int i = 0; i < item->childCount(); ++i) remember(item->child(i), path + "\n" + item->child(i)->text(0));
    };
    for (int g = 0; g < tree->topLevelItemCount(); ++g) remember(tree->topLevelItem(g), tree->topLevelItem(g)->text(0));
    const int scroll = tree->verticalScrollBar()->value();
    tree->setUpdatesEnabled(false);
    tree->clear();
    std::function<void(QTreeWidgetItem*, const TreeNode&, const QString&)> build =
        [&](QTreeWidgetItem* parent, const TreeNode& node, const QString& path) {
            auto* item = new QTreeWidgetItem(parent, {node.text});
            item->setData(0, kValueRole, node.value);
            item->setToolTip(0, node.value.isEmpty() ? node.text : node.text + ": " + node.value);
            for (const TreeNode& kid : node.kids) build(item, kid, path + "\n" + kid.text);
            item->setExpanded(open.contains(path));
        };
    for (const TreeNode& g : groups) {
        auto* group = new QTreeWidgetItem(tree, {g.text});
        for (const TreeNode& kid : g.kids) build(group, kid, g.text + "\n" + kid.text);
        group->setExpanded(first ? openGroups.isEmpty() || openGroups.contains(g.text) : open.contains(g.text));
    }
    tree->setProperty("filled", true);
    tree->setUpdatesEnabled(true);
    tree->verticalScrollBar()->setValue(scroll);
}

// Shows only the rows that match the tree's search text (its "search" property; case-insensitive, in a row's text or
// value), with the rows above them, opened so the match shows, and everything under a matching row. The rows that
// were open before a search are open again once it is cleared.
void filterTree(QTreeWidget* tree) {
    const QString text = tree->property("search").toString().trimmed();
    std::function<QString(const QTreeWidgetItem*)> pathOf = [&](const QTreeWidgetItem* item) {
        return item->parent() ? pathOf(item->parent()) + "\n" + item->text(0) : item->text(0);
    };
    std::function<void(QTreeWidgetItem*, const std::function<void(QTreeWidgetItem*)>&)> each =
        [&](QTreeWidgetItem* item, const std::function<void(QTreeWidgetItem*)>& f) {
            f(item);
            for (int i = 0; i < item->childCount(); ++i) each(item->child(i), f);
        };
    auto all = [&](const std::function<void(QTreeWidgetItem*)>& f) {
        for (int g = 0; g < tree->topLevelItemCount(); ++g) each(tree->topLevelItem(g), f);
    };
    tree->setUpdatesEnabled(false);
    if (text.isEmpty()) {
        const QStringList before = tree->property("openBeforeSearch").toStringList();
        const bool searched = tree->property("searched").toBool();
        all([&](QTreeWidgetItem* item) {
            item->setHidden(false);
            if (searched) item->setExpanded(before.contains(pathOf(item)));
        });
        tree->setProperty("searched", false);
    } else {
        if (!tree->property("searched").toBool()) {
            QStringList open;
            all([&](QTreeWidgetItem* item) {
                if (item->isExpanded()) open << pathOf(item);
            });
            tree->setProperty("openBeforeSearch", open);
            tree->setProperty("searched", true);
        }
        auto matches = [&](const QTreeWidgetItem* item) {
            return item->text(0).contains(text, Qt::CaseInsensitive) ||
                   item->data(0, kValueRole).toString().contains(text, Qt::CaseInsensitive);
        };
        // Returns whether the item or a row under it matches; `shown` is true under a matching row.
        std::function<bool(QTreeWidgetItem*, bool)> visit = [&](QTreeWidgetItem* item, bool shown) {
            const bool self = matches(item);
            bool below = false;
            for (int i = 0; i < item->childCount(); ++i) below = visit(item->child(i), shown || self) || below;
            item->setHidden(!(shown || self || below));
            item->setExpanded(below);
            return self || below;
        };
        for (int g = 0; g < tree->topLevelItemCount(); ++g) visit(tree->topLevelItem(g), false);
    }
    tree->setUpdatesEnabled(true);
}

// A tree with a search box above it (see filterTree).
QWidget* withSearch(QTreeWidget* tree, const QString& hint) {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 4, 0, 0);
    auto* search = new QLineEdit;
    search->setPlaceholderText(hint);
    search->setClearButtonEnabled(true);
    layout->addWidget(search);
    layout->addWidget(tree, 1);
    QObject::connect(search, &QLineEdit::textChanged, tree, [tree](const QString& t) {
        tree->setProperty("search", t);
        filterTree(tree);
    });
    return page;
}

// A stat's sources nested by kind: "Talents: Goddess_of_Knowledge" goes under a "Talents" row, with that kind's total
// (a sum, or a product for additional bonuses, where sources naming the same bucket, "+50% additional (tangle damage
// enhancement)", add up first). Sources without a kind ("Base") stay directly under the stat.
std::vector<TreeNode> nestSources(const std::vector<tob::SheetSource>& sources) {
    std::vector<TreeNode> out;
    std::map<QString, std::size_t> kinds;
    for (const tob::SheetSource& src : sources) {
        const QString text = QString::fromStdString(src.source).replace('_', ' ');
        const QString value = QString::fromStdString(src.value);
        const int colon = text.indexOf(": ");
        if (colon < 0) {
            out.push_back({text, value, {}});
            continue;
        }
        const QString kind = text.left(colon);
        auto [it, added] = kinds.try_emplace(kind, out.size());
        if (added) out.push_back({kind, {}, {}});
        out[it->second].kids.push_back({text.mid(colon + 2), value, {}});
    }
    for (TreeNode& kind : out) {
        if (kind.kids.empty()) continue;
        const bool additional = kind.kids.front().value.contains("additional");
        const bool percent = kind.kids.front().value.contains('%');
        double total = additional ? 1.0 : 0.0;
        std::map<QString, double> buckets;
        static const QRegularExpression kBucket(R"(\(([^)]+)\)$)");
        for (const TreeNode& k : kind.kids) {
            const double v = QStringView(k.value).left(k.value.indexOf(QRegularExpression("[^-+0-9.e]"))).toDouble();
            if (!additional) total += v;
            else if (const QRegularExpressionMatch b = kBucket.match(k.value); b.hasMatch()) buckets[b.captured(1)] += v;
            else total *= 1.0 + v / 100.0;
        }
        for (const auto& [name, sum] : buckets) total *= 1.0 + sum / 100.0;
        kind.value = additional ? QString("x%1").arg(total, 0, 'f', 3)
                                : QString("%1%2%3").arg(total >= 0 ? "+" : "").arg(total, 0, 'g', 4).arg(percent ? "%" : "");
    }
    return out;
}

void removeString(nlohmann::json& list, const std::string& value) {
    if (!list.is_array()) return;
    list.erase(std::remove(list.begin(), list.end(), nlohmann::json(value)), list.end());
}

// Fusion style with a dark or light palette, the same on every Windows version.
// Windows draws the title bar itself; DWM switches it to dark (Windows 10 20H1+ and 11).
bool g_darkTitleBars = false;

void setTitleBarDark(QWidget* window, bool dark) {
#ifdef Q_OS_WIN
    const HWND hwnd = reinterpret_cast<HWND>(window->winId());
    const BOOL value = dark ? TRUE : FALSE;
    constexpr DWORD kUseImmersiveDarkMode = 20;   // DWMWA_USE_IMMERSIVE_DARK_MODE
    DwmSetWindowAttribute(hwnd, kUseImmersiveDarkMode, &value, sizeof(value));
    SetWindowPos(hwnd, nullptr, 0, 0, 0, 0, SWP_NOMOVE | SWP_NOSIZE | SWP_NOZORDER | SWP_FRAMECHANGED);   // redraw now
#else
    (void)window;
    (void)dark;
#endif
}

// Gives every window shown later (dialogs, message boxes) the current title bar.
class TitleBarFilter : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* object, QEvent* event) override {
        // Only real windows and dialogs: tooltips, menus and dropdown lists are windows too, and
        // forcing a frame redraw on them hides them again straight away.
        if (event->type() == QEvent::Show)
            if (auto* w = qobject_cast<QWidget*>(object); w && w->isWindow()) {
                const Qt::WindowType type = w->windowType();
                if (type == Qt::Window || type == Qt::Dialog) setTitleBarDark(w, g_darkTitleBars);
            }
        return false;
    }
};

// Ctrl+Z / Ctrl+Y: a text, number or search box keeps them only while it has typing of its own to undo or redo; else
// they go on to the build's Undo and Redo. (Qt's boxes take them whenever they are editable, so with the focus left
// in any box the build's Undo never ran: alpha feedback, 2026-11-01.)
class UndoKeyFilter : public QObject {
public:
    using QObject::QObject;
    bool eventFilter(QObject* object, QEvent* event) override {
        if (event->type() != QEvent::ShortcutOverride) return false;
        auto* key = static_cast<QKeyEvent*>(event);
        const bool undo = key->matches(QKeySequence::Undo), redo = key->matches(QKeySequence::Redo);
        auto* widget = qobject_cast<QWidget*>(object);
        if ((!undo && !redo) || !widget) return false;
        QLineEdit* line = qobject_cast<QLineEdit*>(widget);
        if (auto* spin = qobject_cast<QAbstractSpinBox*>(widget); !line && spin) line = spin->findChild<QLineEdit*>();
        if (auto* combo = qobject_cast<QComboBox*>(widget); !line && combo) line = combo->lineEdit();
        const QTextDocument* doc = nullptr;
        bool readOnly = false;
        if (auto* plain = qobject_cast<QPlainTextEdit*>(widget)) doc = plain->document(), readOnly = plain->isReadOnly();
        if (auto* text = qobject_cast<QTextEdit*>(widget)) doc = text->document(), readOnly = text->isReadOnly();
        bool own = false;
        if (line) own = !line->isReadOnly() && (undo ? line->isUndoAvailable() : line->isRedoAvailable());
        else if (doc) own = !readOnly && (undo ? doc->isUndoAvailable() : doc->isRedoAvailable());
        else return false;
        if (own) return false;
        key->ignore();   // not taken: the shortcut goes to the window's Undo / Redo
        return true;
    }
};

void applyTheme(bool dark) {
    static TitleBarFilter* filter = [] {
        auto* f = new TitleBarFilter(qApp);
        qApp->installEventFilter(f);
        return f;
    }();
    (void)filter;
    g_darkTitleBars = dark;
    for (QWidget* w : QApplication::topLevelWidgets())
        if (w->isVisible() && (w->windowType() == Qt::Window || w->windowType() == Qt::Dialog)) setTitleBarDark(w, dark);

    if (!dynamic_cast<HoverStyle*>(QApplication::style())) QApplication::setStyle(new HoverStyle);
    if (!dark) {
        QApplication::setPalette(QApplication::style()->standardPalette());
        return;
    }
    QPalette p;
    const QColor window(37, 37, 38), base(30, 30, 30), alternate(45, 45, 48), text(220, 220, 220),
        disabled(128, 128, 128), highlight(42, 130, 218);
    p.setColor(QPalette::Window, window);
    p.setColor(QPalette::WindowText, text);
    p.setColor(QPalette::Base, base);
    p.setColor(QPalette::AlternateBase, alternate);
    p.setColor(QPalette::ToolTipBase, alternate);
    p.setColor(QPalette::ToolTipText, text);
    p.setColor(QPalette::PlaceholderText, disabled);
    p.setColor(QPalette::Text, text);
    p.setColor(QPalette::Button, alternate);
    p.setColor(QPalette::ButtonText, text);
    p.setColor(QPalette::BrightText, Qt::red);
    p.setColor(QPalette::Link, QColor(90, 160, 240));
    p.setColor(QPalette::Highlight, highlight);
    p.setColor(QPalette::HighlightedText, Qt::white);
    p.setColor(QPalette::Mid, QColor(60, 60, 60));
    p.setColor(QPalette::Dark, QColor(25, 25, 25));
    p.setColor(QPalette::Light, QColor(70, 70, 70));
    for (auto role : {QPalette::WindowText, QPalette::Text, QPalette::ButtonText})
        p.setColor(QPalette::Disabled, role, disabled);
    QApplication::setPalette(p);
}

nlohmann::json emptyBuild() {
    return {{"schema", 1},
            {"skills", {{"main", ""}, {"active", nlohmann::json::array()}, {"passive", nlohmann::json::array()}}},
            {"items", nlohmann::json::array()},
            {"config", {{"flags", nlohmann::json::array()}, {"vars", nlohmann::json::object()}}}};
}

} // namespace

// The owner's hand-kept tables the Hero page reads with the crafting data: Hero Memory tiers seen in game that tlidb
// lacks, and where the game draws linked trait trees (from the owner's screenshots).
static void addOwnerTables(nlohmann::json& crafting, const QDir& json) {
    for (const char* name : {"memory_tiers_owner", "hero_tree_layouts_owner"})
        if (const QString file = json.filePath(QString(name) + ".json"); QFile::exists(file)) crafting[name] = readJsonFile(file);
}

MainWindow::MainWindow(QWidget* parent) : QMainWindow(parent) {
    // The toolbar: File, Undo and Redo, then Import / Share, View and Help as drop-downs (the build's name is in the
    // window title).
    auto* toolbar = addToolBar("Build");
    toolbar->setMovable(false);
    auto dropDown = [toolbar](const QString& text) {
        auto* button = new QToolButton;
        button->setText(text);
        button->setPopupMode(QToolButton::InstantPopup);
        button->setStyleSheet("QToolButton::menu-indicator { image: none; width: 0px; }");   // no arrow (testers)
        auto* menu = new QMenu(button);
        button->setMenu(menu);
        toolbar->addWidget(button);
        return menu;
    };
    QMenu* file = dropDown("File");
    QAction* newAction = file->addAction("New");
    QAction* open = file->addAction("Open...");
    // Recent builds: the last ten opened or saved, newest first.
    recentMenu_ = file->addMenu("Recent");
    connect(recentMenu_, &QMenu::aboutToShow, this, &MainWindow::fillRecentMenu);
    file->addSeparator();
    QAction* save = file->addAction("Save");
    QAction* saveAs = file->addAction("Save as...");
    QAction* reload = file->addAction("Reload");
    // A drop-down's actions are only in a hidden menu: on the window too, so their shortcuts work.
    addActions({newAction, open, save, saveAs});
    newAction->setShortcut(QKeySequence::New);
    open->setShortcut(QKeySequence::Open);
    save->setShortcut(QKeySequence::Save);
    saveAs->setShortcut(QKeySequence::SaveAs);
    connect(newAction, &QAction::triggered, this, &MainWindow::newBuild);
    connect(open, &QAction::triggered, this, &MainWindow::openBuild);
    connect(save, &QAction::triggered, this, &MainWindow::saveBuild);
    connect(saveAs, &QAction::triggered, this, &MainWindow::saveBuildAs);
    connect(reload, &QAction::triggered, this, [this] {
        if (!buildPath_.isEmpty() && confirmDiscard()) loadBuildPath(buildPath_);
    });
    // Undo / Redo of build edits. A text box being typed in keeps Ctrl+Z for its own text (UndoKeyFilter).
    qApp->installEventFilter(new UndoKeyFilter(this));
    undoAction_ = toolbar->addAction("Undo");
    redoAction_ = toolbar->addAction("Redo");
    undoAction_->setShortcut(QKeySequence::Undo);
    redoAction_->setShortcut(QKeySequence::Redo);
    undoAction_->setToolTip("Undo the last change to the build (Ctrl+Z)");
    redoAction_->setToolTip("Redo the change undone last (Ctrl+Y)");
    connect(undoAction_, &QAction::triggered, this, [this] { undoRedo(false); });
    connect(redoAction_, &QAction::triggered, this, [this] { undoRedo(true); });
    updateHistoryActions();
    // Import / Share: the character from the game's log, and share codes (the whole build as one line of text, to
    // paste in a chat).
    QMenu* share = dropDown("Import / Share");
    share->setToolTipsVisible(true);
    QAction* gameImport = share->addAction("Import from game...");
    QAction* importCode = share->addAction("Import share code...");
    importCode->setToolTip("Open a build from a share code");
    share->addSeparator();
    QAction* copyCode = share->addAction("Copy share code");
    copyCode->setToolTip("Copy this build as a share code (paste it in a chat; Import share code reads it back)");
    connect(copyCode, &QAction::triggered, this, [this] {
        if (!loaded_) return;
        const QString code = sharecode::encode(build_);
        QGuiApplication::clipboard()->setText(code);
        statusBar()->showMessage(QString("Share code copied (%1 characters)").arg(code.size()), 5000);
    });
    connect(importCode, &QAction::triggered, this, [this] {
        if (!confirmDiscard()) return;
        QDialog dialog(this);
        dialog.setWindowTitle("Import code");
        auto* layout = new QVBoxLayout(&dialog);
        layout->addWidget(new QLabel("Paste a share code (it starts with TOB1:)"));
        auto* text = new QPlainTextEdit;
        const QString clip = QGuiApplication::clipboard()->text().trimmed();
        if (clip.startsWith("TOB1:")) text->setPlainText(clip);
        layout->addWidget(text);
        auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
        layout->addWidget(buttons);
        connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
        connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
        dialog.resize(520, 260);
        if (dialog.exec() != QDialog::Accepted) return;
        const auto build = sharecode::decode(text->toPlainText());
        if (!build) {
            QMessageBox::warning(this, "Import code", "That is not a TorchOfBuilding share code.");
            return;
        }
        buildPath_.clear();
        setBuild(*build);
        setDirty(true);   // not saved anywhere yet
    });
    // The character from the game's own log: the game writes it there on login. The dialog picks which tabs to
    // replace and holds the game folder setting.
    gameImport->setToolTip("Replace the ticked parts of the build (hero, talents, slates, Pactspirits, skills, gear) with "
                           "your character's, read from the game's log (log in to the character first)");
    connect(gameImport, &QAction::triggered, this, [this] { openGameImport(); });
    // View: dark mode is the default; the choice is remembered between runs.
    QAction* dark = dropDown("View")->addAction("Dark mode");
    dark->setCheckable(true);
    dark->setChecked(QSettings().value("darkMode", true).toBool());
    applyTheme(dark->isChecked());
    connect(dark, &QAction::toggled, this, [](bool on) {
        QSettings().setValue("darkMode", on);
        applyTheme(on);
    });
    // Settings: performance options, animations that can be switched off (on by default; remembered between runs).
    QMenu* settingsMenu = dropDown("Settings");
    settingsMenu->setToolTipsVisible(true);
    settingsMenu->addSection("Performance");
    QAction* talentEffects = settingsMenu->addAction("Talent page effects");
    talentEffects->setObjectName("settingTalentEffects");
    talentEffects->setCheckable(true);
    talentEffects->setChecked(effects::talentPage());
    talentEffects->setToolTip("Sparks drifting over the Talents tab, as in game");
    connect(talentEffects, &QAction::toggled, this, [](bool on) { effects::setTalentPage(on); });
    QAction* slateAnimations = settingsMenu->addAction("Slate animations");
    slateAnimations->setObjectName("settingSlateAnimations");
    slateAnimations->setCheckable(true);
    slateAnimations->setChecked(effects::slateAnimations());
    slateAnimations->setToolTip("Drifting nebulae, twinkling stars and moving cells on the slate board; off shows a still frame");
    connect(slateAnimations, &QAction::toggled, this, [](bool on) { effects::setSlateAnimations(on); });
    // Help: the patch notes (also shown once when a new version first opens), the read-me and About (the fan-made notice).
    QMenu* help = dropDown("Help");
    connect(help->addAction("Patch notes"), &QAction::triggered, this, [this] { showTextFile("PATCH_NOTES.txt", "Patch notes"); });
    connect(help->addAction("Read me"), &QAction::triggered, this, [this] { showTextFile("README.txt", "Read me"); });
    connect(help->addAction("About TorchOfBuilding"), &QAction::triggered, this, [this] {
        QMessageBox::about(this, "About TorchOfBuilding",
                           "<h3>TorchOfBuilding " TOB_VERSION "</h3>"
                           "<p>An offline build planner and DPS calculator for Torchlight Infinite.</p>"
                           "<p>TorchOfBuilding is a free, fan-made tool. It is not made, endorsed or supported by XD Inc., "
                           "the developer and publisher of Torchlight Infinite. Torchlight Infinite, its names and its art "
                           "belong to XD Inc.</p>");
    });

    recalcTimer_ = new QTimer(this);
    recalcTimer_->setSingleShot(true);
    recalcTimer_->setInterval(300);   // typing in a line editor recalculates once it pauses
    connect(recalcTimer_, &QTimer::timeout, this, [this] {
        commitEdit();
        recalculate();
        if (rebuildPending_) rebuildConfigPanel();
        rebuildPending_ = false;
    });
    // Unsaved changes are written aside every minute, and offered back after a crash.
    autosaveTimer_ = new QTimer(this);
    const int autosaveMs = qEnvironmentVariableIntValue("TOB_AUTOSAVE_MS");   // dev: a shorter interval for the UI test
    autosaveTimer_->setInterval(autosaveMs > 0 ? autosaveMs : 60 * 1000);
    connect(autosaveTimer_, &QTimer::timeout, this, &MainWindow::writeAutosave);
    autosaveTimer_->start();

    // Config tab: enemy, conditions and values.
    auto* panel = new QWidget;
    auto* panelLayout = new QVBoxLayout(panel);
    auto* enemyBox = new QGroupBox("Enemy");
    auto* enemyForm = new QFormLayout(enemyBox);
    enemyForm->addRow("Elemental / erosion resistance", enemyRes_ = percentSpin(30));
    enemyForm->addRow("Armor mitigation, physical", armorPhys_ = percentSpin(50));
    enemyForm->addRow("Armor mitigation, non-physical", armorNonPhys_ = percentSpin(30));
    panelLayout->addWidget(enemyBox);
    auto* flagsBox = new QGroupBox("Conditions");
    flagsForm_ = new QFormLayout(flagsBox);
    panelLayout->addWidget(flagsBox);
    auto* varsBox = new QGroupBox("Values (auto = engine default)");
    varsForm_ = new QFormLayout(varsBox);
    panelLayout->addWidget(varsBox);
    // Modifier lines no editor produces yet (a buff from an unmodelled mechanic, a line to try out).
    auto* extraBox = new QGroupBox("Extra modifiers");
    auto* extraLayout = new QVBoxLayout(extraBox);
    auto* extraHint = new QLabel("One affix per row, as shown in game. They count like any other source.");
    extraHint->setWordWrap(true);
    extraLayout->addWidget(extraHint);
    extraLines_ = new QPlainTextEdit;
    extraLines_->setMinimumHeight(110);
    extraLayout->addWidget(extraLines_);
    panelLayout->addWidget(extraBox);
    connect(extraLines_, &QPlainTextEdit::textChanged, this, [this] {
        if (updating_ || !loaded_) return;
        nlohmann::json lines = nlohmann::json::array();
        for (const QString& l : extraLines_->toPlainText().split('\n'))
            if (!l.trimmed().isEmpty()) lines.push_back(l.trimmed().toStdString());
        if (lines.empty()) build_.erase("extra_lines");
        else build_["extra_lines"] = lines;
        buildEdited(true);
    });
    panelLayout->addStretch(1);
    auto* configScroll = new QScrollArea;
    configScroll->setWidget(panel);
    configScroll->setWidgetResizable(true);
    for (QDoubleSpinBox* s : {enemyRes_, armorPhys_, armorNonPhys_})
        connect(s, &QDoubleSpinBox::valueChanged, this, &MainWindow::setEnemy);

    auto* editTabs = new QTabWidget;
    editTabs->setMinimumWidth(420);

    // Right: results and line report.
    output_ = new QTextBrowser;
    auto* linesPage = new QWidget;
    auto* linesLayout = new QVBoxLayout(linesPage);
    lineFilter_ = new QComboBox;
    lineFilter_->addItems({"Unsupported", "All", "Used", "No DPS effect"});
    lineSearch_ = new QLineEdit;
    lineSearch_->setPlaceholderText("Search affixes, sources and reasons");
    lineSearch_->setClearButtonEnabled(true);
    auto* lineBar = new QHBoxLayout;
    lineBar->addWidget(lineFilter_);
    lineBar->addWidget(lineSearch_, 1);
    linesLayout->addLayout(lineBar);
    lines_ = new QTableWidget(0, 4);
    lines_->setHorizontalHeaderLabels({"Status", "Source", "Affix", "Reason"});
    lines_->horizontalHeader()->setSectionResizeMode(2, QHeaderView::Stretch);
    lines_->horizontalHeader()->setSectionResizeMode(1, QHeaderView::ResizeToContents);
    lines_->setEditTriggers(QAbstractItemView::NoEditTriggers);
    lines_->setWordWrap(true);
    linesLayout->addWidget(lines_);
    connect(lineFilter_, &QComboBox::currentIndexChanged, this, &MainWindow::showLines);
    connect(lineSearch_, &QLineEdit::textChanged, this, &MainWindow::showLines);
    sheet_ = makeSheetTree();
    calcs_ = makeSheetTree();
    auto* resultTabs = new QTabWidget;
    // Main: DPS and Defences at a glance.
    auto* mainPage = new QWidget;
    auto* mainLayout = new QVBoxLayout(mainPage);
    mainLayout->setContentsMargins(0, 0, 0, 0);
    auto heading = [mainLayout](const QString& text) {
        auto* label = new QLabel(text);
        QFont f = label->font();
        f.setBold(true);
        f.setPointSizeF(f.pointSizeF() * 1.15);
        label->setFont(f);
        label->setContentsMargins(6, 6, 6, 0);
        mainLayout->addWidget(label);
    };
    heading("DPS");
    // The headline part is as tall as its text; the picked skill's rows take the rest.
    output_->setFrameShape(QFrame::NoFrame);
    output_->setVerticalScrollBarPolicy(Qt::ScrollBarAlwaysOff);
    connect(output_->document()->documentLayout(), &QAbstractTextDocumentLayout::documentSizeChanged, this,
            [this](const QSizeF& size) { output_->setFixedHeight(static_cast<int>(std::ceil(size.height())) + 2); });
    mainLayout->addWidget(output_);
    dpsSkill_ = new QComboBox;
    dpsSkill_->setObjectName("dpsSkill");
    dpsSkill_->setToolTip("The skill whose numbers show below and on the Sheet and Calcs: the main skill or a skill ticked "
                          "\"Full DPS\" on the Skills tab");
    dpsSkill_->hide();
    mainLayout->addWidget(dpsSkill_);
    dpsRows_ = new QTextBrowser;
    dpsRows_->setFrameShape(QFrame::NoFrame);
    mainLayout->addWidget(dpsRows_, 1);
    heading("Defences");
    // The lower half: the Life and Mana orbs, and the other defences under them.
    auto* defencePage = new QWidget;
    auto* defenceLayout = new QVBoxLayout(defencePage);
    defenceLayout->setContentsMargins(0, 0, 0, 0);
    defenceLayout->setSpacing(0);
    defences_ = new DefenceGlance;
    defenceLayout->addWidget(defences_);
    defenceStats_ = new QTextBrowser;
    defenceStats_->setFrameShape(QFrame::NoFrame);
    defenceLayout->addWidget(defenceStats_, 1);
    mainLayout->addWidget(defencePage, 1);
    resultTabs->addTab(mainPage, "Main");
    // The Sheet and Calcs show one skill: the main skill, or one ticked "Full DPS" on the Skills tab.
    auto withSkillPicker = [this](QWidget* page, QComboBox*& picker, const QString& name) {
        auto* wrap = new QWidget;
        auto* v = new QVBoxLayout(wrap);
        v->setContentsMargins(0, 4, 0, 0);
        picker = new QComboBox;
        picker->setObjectName(name);
        picker->setToolTip("The skill this shows: the main skill or a skill ticked \"Full DPS\" on the Skills tab");
        picker->hide();
        v->addWidget(picker);
        v->addWidget(page, 1);
        return wrap;
    };
    resultTabs->addTab(withSkillPicker(withSearch(sheet_, "Search stats and sources (e.g. Spell Damage, Helmet)"), sheetSkill_,
                                       "sheetSkill"),
                       "Sheet");
    resultTabs->addTab(withSkillPicker(withSearch(calcs_, "Search the calculation"), calcsSkill_, "calcsSkill"), "Calcs");
    for (QComboBox* picker : {sheetSkill_, calcsSkill_, dpsSkill_})
        connect(picker, &QComboBox::currentIndexChanged, this, [this, picker](int index) {
            if (updating_ || index < 0) return;
            for (QComboBox* other : {sheetSkill_, calcsSkill_, dpsSkill_}) {
                if (other == picker) continue;
                const QSignalBlocker block(other);
                other->setCurrentIndex(index);
            }
            showSkillDetails();
        });
    resultTabs->addTab(linesPage, "Affixes");
    addAnalysisTabs(resultTabs);
    // The line table is slow to fill, so it is refreshed only while it is shown.
    connect(resultTabs, &QTabWidget::currentChanged, this, [this, linesPage, resultTabs] {
        if (resultTabs->currentWidget() == linesPage && linesStale_) showLines();
    });

    // Like Path of Building: results in a narrow panel on the left, the editors take the rest. The
    // divider position is remembered between runs.
    auto* splitter = new QSplitter;
    splitter->addWidget(resultTabs);
    splitter->addWidget(editTabs);
    splitter->setStretchFactor(0, 0);
    splitter->setStretchFactor(1, 1);
    resultTabs->setMinimumWidth(300);
    splitter->setSizes({420, 1000});
    if (const QByteArray state = QSettings().value("splitter").toByteArray(); !state.isEmpty()) splitter->restoreState(state);
    connect(splitter, &QSplitter::splitterMoved, this, [splitter] { QSettings().setValue("splitter", splitter->saveState()); });
    setCentralWidget(splitter);

    dataDir_ = findDataDir();
    if (dataDir_.isEmpty()) {
        output_->setHtml("<h2>Game data not found</h2><p>Could not find <code>data/json</code> next to the program "
                         "or above the working directory.</p>");
        return;
    }
    try {
        data_ = GameData::load(QDir::toNativeSeparators(dataDir_).toStdString());
        setSkillIconDir(QDir(dataDir_).filePath("icons"));
        loadGameImages(dataDir_);
        const QDir json(QDir(dataDir_).filePath("json"));
        craftData_.legendaries = readJsonFile(json.filePath("legendaries.json"));
        craftData_.gearTypes = readJsonFile(json.filePath("gear_types.json"));
        craftData_.vorax = readJsonFile(json.filePath("vorax.json"));
        craftData_.crafting = readJsonFile(json.filePath("crafting.json"));
        addOwnerTables(craftData_.crafting, json);
        craftData_.prisms = readJsonFile(json.filePath("prisms.json"));
        craftData_.slates = readJsonFile(json.filePath("slates.json"));
        craftData_.pactspirits = readJsonFile(json.filePath("pactspirits.json"));
        craftData_.fates = readJsonFile(json.filePath("fates.json"));
        craftData_.followers = {{"letters", readJsonFile(json.filePath("followers.json"))},
                                {"mods", readJsonFile(json.filePath("follower_mods.json"))}};
        if (QFile::exists(json.filePath("item_ids.json"))) craftData_.itemIds = readJsonFile(json.filePath("item_ids.json"));
        // The game's hero ids (hand-kept), read with the item ids.
        if (QFile::exists(json.filePath("hero_ids_owner.json")) && craftData_.itemIds.is_object())
            craftData_.itemIds["heroes"] = readJsonFile(json.filePath("hero_ids_owner.json")).value("heroes", nlohmann::json::object());
    } catch (const std::exception& e) {
        output_->setHtml("<h2>Could not load game data</h2><p>" + html(e.what()) + "</p>");
        return;
    }

    // The editors' "what if" DPS for tooltips and ranked lists: NaN when a variant cannot be worked out, as the main
    // recalculation shows "Calculation failed" instead of letting the error out (ranked lists run it on worker threads).
    const auto dpsOf = [this](const nlohmann::json& b) {
        try {
            return buildDps(data_, b);
        } catch (const std::exception&) {
            return std::numeric_limits<double>::quiet_NaN();
        }
    };
    skillsEditor_ = new SkillsEditor(data_.skills, data_.traits);
    skillsEditor_->setModuleAffixes(data_.moduleAffixes);
    skillsEditor_->setDpsFunction(dpsOf);
    gearEditor_ = new GearEditor(craftData_);
    gearEditor_->setDpsFunction(dpsOf);
    heroEditor_ = new HeroEditor(data_.traits, craftData_.crafting);
    heroEditor_->setSkills(data_.skills);
    talentEditor_ = new TalentEditor(data_.boards, craftData_.prisms);
    talentEditor_->setDpsFunction(dpsOf);
    editTabs->addTab(withBanner(heroEditor_, GamePart::Hero), "Hero");
    editTabs->addTab(withBanner(talentEditor_, GamePart::Talents), "Talents");
    slateEditor_ = new SlateEditor(craftData_.slates);
    slateEditor_->setDpsFunction(dpsOf);
    editTabs->addTab(withBanner(slateEditor_, GamePart::Slates), "Slates");
    pactEditor_ = new PactEditor(craftData_.pactspirits, craftData_.fates);
    editTabs->addTab(withBanner(pactEditor_, GamePart::Pacts), "Pactspirits");
    followerEditor_ = new FollowerEditor(craftData_.followers, data_.skills);
    editTabs->addTab(followerEditor_, "Follower");
    editTabs->addTab(withBanner(skillsEditor_, GamePart::Skills), "Skills");
    editTabs->addTab(withBanner(gearEditor_, GamePart::Gear), "Gear");
    editTabs->addTab(configScroll, "Config");
    connect(skillsEditor_, &SkillsEditor::changed, this, [this] { buildEdited(true); });
    // An item that replaces the main skill (Immolating World) changes slot 1.
    connect(gearEditor_, &GearEditor::changed, this, [this] {
        if (SkillsEditor::applyGrantedMain(build_, data_.skills)) skillsEditor_->setBuild(&build_);
        buildEdited(true);
    });
    connect(talentEditor_, &TalentEditor::changed, this, [this] { buildEdited(true); });
    connect(slateEditor_, &SlateEditor::changed, this, [this] { buildEdited(true); });
    connect(pactEditor_, &PactEditor::changed, this, [this] { buildEdited(true); });
    connect(followerEditor_, &FollowerEditor::changed, this, [this] { buildEdited(true); });
    connect(heroEditor_, &HeroEditor::changed, this, &MainWindow::heroChanged);

    // An autosave left by a run that ended with unsaved changes; read before the example build (loading it, a clean
    // build, removes the file).
    nlohmann::json autosave;
    if (QFile in(autosavePath()); in.open(QIODevice::ReadOnly))
        autosave = nlohmann::json::parse(in.readAll().toStdString(), nullptr, false);
    openStartBuild();

    // The first time a version opens, its patch notes come up once (not for the TOB_SHOT and TOB_UITEST dev hooks).
    if (QSettings().value("patchNotesSeen").toString() != TOB_VERSION && qEnvironmentVariableIsEmpty("TOB_SHOT") &&
        qEnvironmentVariableIsEmpty("TOB_UITEST")) {
        QSettings().setValue("patchNotesSeen", TOB_VERSION);
        QTimer::singleShot(0, this, [this] { showTextFile("PATCH_NOTES.txt", "Patch notes"); });
    }
    if (autosave.is_object() && autosave.contains("build") && qEnvironmentVariableIsEmpty("TOB_SHOT") &&
        (qEnvironmentVariableIsEmpty("TOB_UITEST") || qEnvironmentVariableIsSet("TOB_UITEST_RECOVER")))
        QTimer::singleShot(0, this, [this, autosave] { offerRecovery(autosave); });
}

void MainWindow::showTextFile(const QString& file, const QString& title) {
    // The package has the file next to the exe; a checkout keeps it in tools/release (the read-me as ALPHA_README.txt).
    QString path = QDir(QCoreApplication::applicationDirPath()).filePath(file);
    if (!QFileInfo::exists(path))
        path = QDir(dataDir_).filePath(QString("../tools/release/") + (file == "README.txt" ? "ALPHA_README.txt" : file));
    QFile in(path);
    if (!in.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QMessageBox::information(this, title, file + " was not found next to TorchOfBuilding.exe.");
        return;
    }
    QDialog dialog(this);
    dialog.setWindowTitle(title + " - TorchOfBuilding " TOB_VERSION);
    auto* layout = new QVBoxLayout(&dialog);
    auto* text = new QPlainTextEdit(QString::fromUtf8(in.readAll()));
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    text->setFont(QFontDatabase::systemFont(QFontDatabase::FixedFont));   // the notes line up in columns
    layout->addWidget(text);
    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Close);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(820, 640);
    dialog.exec();
}

void MainWindow::closeEvent(QCloseEvent* event) {
    if (!confirmDiscard()) {
        event->ignore();
        return;
    }
    event->accept();
    if (talentEditor_) talentEditor_->waitForDps();   // a talent hover's DPS work uses the game data
    // Closing the window ends the app, whatever else is open (a closed app was once left running with no window,
    // 2026-10-31; Qt's quit-on-last-window did not fire).
    QCoreApplication::quit();
}

bool MainWindow::confirmDiscard() {
    if (!dirty_) return true;
    const auto answer = QMessageBox::question(this, "Unsaved changes", "Save the changes to this build first?",
                                              QMessageBox::Save | QMessageBox::Discard | QMessageBox::Cancel);
    if (answer == QMessageBox::Save) return saveBuild();
    if (answer == QMessageBox::Discard) removeAutosave();
    return answer == QMessageBox::Discard;
}

// The app opens on a fresh new build (owner, 2026-11-10; it opened Mia's second Sage setup before).
// Dev: TOB_OPEN=<build.json> opens that build instead. The TOB_SHOT and TOB_UITEST hooks open Mia_Sage_2 (else the
// owner's Youga) unless TOB_OPEN says otherwise: their checks are written against a full build. TOB_UITEST_FRESH checks
// the plain start, so it opens as the app does.
void MainWindow::openStartBuild() {
    const QString openPath = qEnvironmentVariable("TOB_OPEN");
    const bool devHook = (!qEnvironmentVariableIsEmpty("TOB_SHOT") || !qEnvironmentVariableIsEmpty("TOB_UITEST")) &&
                         !qEnvironmentVariableIsSet("TOB_UITEST_FRESH");
    const QString example = QDir(dataDir_).filePath("builds/Mia_Sage_2.json");
    const QString youga = QDir(dataDir_).filePath("builds/youga_ultimate_one.json");
    if (!openPath.isEmpty() && QFileInfo::exists(openPath)) loadBuildPath(openPath);
    else if (devHook && QFileInfo::exists(example)) loadBuildPath(example);
    else if (devHook && QFileInfo::exists(youga)) loadBuildPath(youga);
    else newBuild();
}

void MainWindow::newBuild() {
    if (!confirmDiscard()) return;
    buildPath_.clear();
    setBuild(emptyBuild());
}

// The game's log: UE_game.log in the folder set with "Game folder..." (the game's install folder, or its Logs folder).
QString MainWindow::gameLogPath(bool ask) {
    QSettings settings;
    auto logIn = [](const QString& dir) {
        for (const QString& p : {QDir(dir).filePath("UE_game.log"), QDir(dir).filePath("UE_game/TorchLight/Saved/Logs/UE_game.log")})
            if (QFileInfo::exists(p)) return p;
        return QString();
    };
    const QString found = logIn(settings.value("gameLogDir").toString());
    if (!found.isEmpty() || !ask) return found;
    return chooseGameFolder() ? logIn(settings.value("gameLogDir").toString()) : QString();
}

bool MainWindow::chooseGameFolder() {
    QSettings settings;
    const QString start = settings.value("gameLogDir", "C:/Program Files (x86)/Steam/steamapps/common/Torchlight Infinite").toString();
    const QString dir = QFileDialog::getExistingDirectory(this, "Torchlight Infinite folder (or its Saved/Logs folder)", start);
    if (dir.isEmpty()) return false;
    settings.setValue("gameLogDir", dir);
    const bool ok = !gameLogPath(false).isEmpty();
    if (!ok)
        QMessageBox::warning(this, "Game folder",
                             "No UE_game.log in that folder or in its UE_game/TorchLight/Saved/Logs folder. Pick the game's "
                             "install folder, or the Logs folder itself.");
    return ok;
}

namespace {

struct GamePartInfo {
    const char* tab;
    const char* what;
};

} // namespace

// The parts in tab order: the Hero part goes before Skills, whose trait supports it places.
static const std::vector<std::pair<int, GamePartInfo>> kGameParts = {
    {3, {"Hero", "hero, trait picks and Hero Memories"}},
    {2, {"Talents", "character level and talent pages (with their Ethereal Prisms)"}},
    {5, {"Slates", "slates and their places on the board"}},
    {4, {"Pactspirits", "battle Pactspirits and their Fates"}},
    {1, {"Skills", "skills and supports"}},
    {0, {"Gear", "worn gear (the items it replaces stay in the inventory)"}},
};

// One section from the game's log. Each replaces only its own part of the build and lists only its own warnings.
MainWindow::PartImport MainWindow::importPart(GamePart part, const std::string& text) {
    PartImport r;
    const QString noCharacter = "Nothing for this part in the game's log. Log in to the character (the game rewrites the "
                                "log each time it starts), then import again.";
    QStringList done, notes, reminders;
    auto addNotes = [&notes](const std::vector<std::string>& list) {
        for (const auto& n : list) notes << QString::fromStdString(n);
    };

    if (part == GamePart::Gear) {
        const auto worn = gamelog::wornItems(text);
        if (worn.empty()) {
            // The game writes only so much of a character at a login, and not always the same parts: the owner's
            // log of 2026-11-08 kept the gear and left out the talents at four logins, then cut the gear
            // ("+bag+...") and kept the talents at all eight logins after the game was restarted: what it cuts stays
            // the same until the game restarts. At the next start the record stopped at "+functions+...", with no
            // "+bag" at all: any login record (GetPlayerData) without gear is a cut one.
            r.failure = text.find("GetPlayerData") != std::string::npos
                            ? "The game's log cut the gear (it writes only so much of a character, and what it leaves out "
                              "stays the same until the game restarts). Restart the game, log in and import again."
                            : noCharacter;
            return r;
        }
        if (craftData_.itemIds.is_null()) {
            r.failure = "data/json/item_ids.json is missing (made by the scraper's `ids` command).";
            return r;
        }
        std::vector<std::pair<std::string, nlohmann::json>> items;
        std::vector<int> energy;
        for (const auto& imported : gamelog::importGear(worn, craftData_, craftData_.itemIds)) {
            if (!imported.craft.is_null()) {
                items.push_back({imported.slot, imported.craft});
                energy.push_back(imported.energy);
            }
            addNotes(imported.notes);
        }
        done << QString("%1 of %2 worn items (equipped; the items they replace stay in the inventory)")
                    .arg(gearEditor_->importItems(items, energy)).arg(worn.size());
    } else if (part == GamePart::Slates) {
        std::vector<std::string> slateNotes;
        nlohmann::json build = loaded_ ? build_ : emptyBuild();
        const nlohmann::json slates =
            gamelog::importSlates(text, data_.boards, craftData_.itemIds, craftData_.slates, build.value("slates", nlohmann::json::array()), slateNotes);
        addNotes(slateNotes);
        if (slates.empty()) {
            r.failure = notes.isEmpty() ? noCharacter : "No slate read: " + notes.join("; ");
            return r;
        }
        build["slates"] = slates;
        setBuild(build, true);   // the Slates tab fills in what Sparks of Moth Fire and the like copy
        done << QString("%1 slates").arg(slates.size());
    } else if (part == GamePart::Pacts) {
        // The game's Pactspirit ids are not on tlidb: the owner's table names them.
        nlohmann::json servants;
        if (const QString owner = QDir(dataDir_).filePath("json/pactspirit_ids_owner.json"); QFileInfo::exists(owner))
            servants = readJsonFile(owner).value("servants", nlohmann::json::object());
        std::vector<std::string> pactNotes;
        const nlohmann::json pacts = gamelog::importPacts(text, craftData_.itemIds, craftData_.fates, servants, pactNotes);
        int found = 0;
        for (const auto& p : pacts) found += p.is_object() ? 1 : 0;
        addNotes(pactNotes);
        if (found == 0) {
            r.failure = notes.isEmpty() ? noCharacter : "No battle Pactspirit read: " + notes.join("; ");
            return r;
        }
        nlohmann::json build = loaded_ ? build_ : emptyBuild();
        addNotes(gamelog::applyPacts(build, pacts));
        PactEditor::writeLines(build, craftData_.pactspirits, craftData_.fates);
        setBuild(build, true);
        done << QString("%1 battle Pactspirits with their Fates").arg(found);
        // The pact notes say when the log cut the page (owner, 2026-10-28, replacing the standing reminder).
    } else {
        const gamelog::Character all = gamelog::importCharacter(text, data_.skills, data_.boards, data_.traits,
                                                                craftData_.itemIds, craftData_.prisms,
                                                                craftData_.crafting.value("memory_revival", nlohmann::json::array()));
        // Only this section's parts go into the build.
        gamelog::Character only;
        if (part == GamePart::Skills) {
            only.skills = all.skills;
            // A Sage's Scent Bottle Ingredients sit on the bottle's skill slot, so they come in with the skills too
            // (the Hero part runs first, before an import of both has the skill).
            only.ingredients = all.ingredients;
            addNotes(all.skillNotes);
            if (all.skills.is_object()) done << "skills";
            for (const auto& [slot, names] : only.ingredients)
                if (!names.empty() && all.skills.is_object()) done << QString("%1 Scent Bottle Ingredients").arg(names.size());
            // Tiers, rolls and a medium's bonus come from the log; the skill notes name what was not read (owner,
            // 2026-10-28, replacing the standing reminder).
        } else if (part == GamePart::Talents) {
            only.talents = all.talents;
            only.level = all.level;
            addNotes(all.talentNotes);
            if (all.level > 0) done << QString("level %1").arg(all.level);
            if (all.talents.is_array()) done << QString("%1 talent pages").arg(all.talents.size());
            // The log lists only a page's first 30 talents; the talent notes name a cut page's doubtful cells, and only
            // when points are missing (owner, 2026-10-28, replacing the standing reminder).
        } else {
            only.hero = all.hero;
            only.traits = all.traits;
            only.memoryLevels = all.memoryLevels;
            only.memories = all.memories;
            only.baseMemory = all.baseMemory;
            // Ingredients for a bottle slot the build already has; the Skills part brings the rest.
            const nlohmann::json active = loaded_ && build_.contains("skills") && build_["skills"].is_object()
                                              ? build_["skills"].value("active", nlohmann::json::array())
                                              : nlohmann::json::array();
            for (const auto& [slot, names] : all.ingredients)
                if (active.is_array() && slot <= static_cast<int>(active.size()) && active[slot - 1].is_object())
                    only.ingredients[slot] = names;
            addNotes(all.heroNotes);
            if (all.traits.is_object()) done << "hero and traits";
            int memories = all.baseMemory.contains("memory") ? 1 : 0;
            for (const auto& m : all.memories) memories += m.is_object() ? 1 : 0;
            if (memories > 0) done << QString("%1 Hero Memories").arg(memories);
            for (const auto& [slot, names] : only.ingredients)
                if (!names.empty()) done << QString("%1 Scent Bottle Ingredients").arg(names.size());
        }
        if (done.isEmpty()) {
            r.failure = noCharacter;
            return r;
        }
        // The editors are reloaded with the build. The Hero tab writes the trait nodes and memory lines on loading,
        // and a trait's Clockwork Core is then placed.
        nlohmann::json build = loaded_ ? build_ : emptyBuild();
        addNotes(gamelog::applyCharacter(build, only));
        setBuild(build, true);
        if (part == GamePart::Hero) heroEditor_->refreshMemoryLines();
        if (SkillsEditor::applyTraitSupports(build_, data_.skills, data_.traits)) {
            skillsEditor_->setBuild(&build_);
            recalculate();
        }
    }
    committed_ = build_;   // what the tabs wrote after loading is part of the import
    r.done = done;
    r.checks = reminders;
    for (const QString& n : notes) r.checks << n;
    return r;
}

// "Import from game...": a box per tab (remembered between runs), the game folder, and one Import for all ticked
// parts. The ticked parts are one undo step. Testers missed the checks in a plain message: with anything to check the
// summary is a warning with the checks in bold red, and they stay on each tab in a banner until dismissed.
void MainWindow::openGameImport() {
    const QString title = "Import from game";
    QDialog dialog(this);
    dialog.setWindowTitle(title);
    auto* layout = new QVBoxLayout(&dialog);
    auto* intro = new QLabel("Reads your character from the game's log: log in to the character first (the game writes "
                             "it to the log at login and rewrites the log each time it starts). Each ticked part replaces "
                             "that tab's part of the build.");
    intro->setWordWrap(true);
    layout->addWidget(intro);

    auto* folderRow = new QHBoxLayout;
    auto* logLabel = new QLabel;
    logLabel->setWordWrap(true);
    auto showLog = [this, logLabel] {
        const QString path = gameLogPath(false);
        logLabel->setText(path.isEmpty() ? "<span style='color:#e05555'>Game folder not set.</span>"
                                         : "Log: " + QDir::toNativeSeparators(path).toHtmlEscaped());
    };
    showLog();
    folderRow->addWidget(logLabel, 1);
    auto* folder = new QPushButton("Game folder...");
    folder->setToolTip("Where Torchlight Infinite is installed (or its Saved\\Logs folder, with UE_game.log)");
    connect(folder, &QPushButton::clicked, &dialog, [this, showLog] {
        chooseGameFolder();
        showLog();
    });
    folderRow->addWidget(folder, 0, Qt::AlignTop);
    layout->addLayout(folderRow);

    auto* box = new QGroupBox("Import");
    auto* boxes = new QVBoxLayout(box);
    QSettings settings;
    const QStringList saved = settings.value("gameImportParts").toStringList();
    std::vector<std::pair<GamePart, QCheckBox*>> checks;
    for (const auto& [id, info] : kGameParts) {
        auto* check = new QCheckBox(QString("%1 - %2").arg(info.tab, info.what));
        check->setChecked(saved.isEmpty() || saved.contains(info.tab));
        boxes->addWidget(check);
        checks.push_back({static_cast<GamePart>(id), check});
    }
    auto* allRow = new QHBoxLayout;
    auto* all = new QPushButton("Tick all");
    auto* none = new QPushButton("Untick all");
    allRow->addWidget(all);
    allRow->addWidget(none);
    allRow->addStretch(1);
    boxes->addLayout(allRow);
    layout->addWidget(box);

    auto* buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel);
    QPushButton* importButton = buttons->button(QDialogButtonBox::Ok);
    importButton->setText("Import");
    auto updateButton = [&checks, importButton] {
        importButton->setEnabled(std::ranges::any_of(checks, [](const auto& c) { return c.second->isChecked(); }));
    };
    for (const auto& c : checks) connect(c.second, &QCheckBox::toggled, &dialog, updateButton);
    connect(all, &QPushButton::clicked, &dialog, [&checks] { for (const auto& c : checks) c.second->setChecked(true); });
    connect(none, &QPushButton::clicked, &dialog, [&checks] { for (const auto& c : checks) c.second->setChecked(false); });
    updateButton();
    connect(buttons, &QDialogButtonBox::accepted, &dialog, &QDialog::accept);
    connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    layout->addWidget(buttons);
    dialog.resize(560, 0);
    if (dialog.exec() != QDialog::Accepted) return;

    QStringList ticked;
    std::vector<GamePart> parts;
    for (const auto& [part, check] : checks)
        if (check->isChecked()) {
            parts.push_back(part);
            ticked << check->text().section(" - ", 0, 0);
        }
    settings.setValue("gameImportParts", ticked);

    const QString path = gameLogPath(true);
    if (path.isEmpty()) return;
    QFile file(path);   // the game keeps the log open; reading alongside it is fine
    if (!file.open(QIODevice::ReadOnly)) {
        QMessageBox::warning(this, title, "Cannot read " + path);
        return;
    }
    // The game appends to its log across sessions; testers have had logs of 3 GB, which do not fit in memory twice
    // (alpha 9 crashed). Each part reads the latest login, near the end, so only the last 256 MB is read, from the
    // first full line, straight into one string.
    constexpr qint64 kMaxLogBytes = 256LL << 20;
    const qint64 size = file.size();
    const qint64 start = std::max<qint64>(0, size - kMaxLogBytes);
    std::string text;
    if (!file.seek(start)) {
        QMessageBox::warning(this, title, "Cannot read " + path);
        return;
    }
    text.resize(static_cast<std::size_t>(size - start));
    const qint64 got = file.read(text.data(), size - start);
    text.resize(static_cast<std::size_t>(std::max<qint64>(0, got)));
    if (start > 0) text.erase(0, std::min(text.size(), text.find('\n') + 1));
    text.erase(0, gamelog::lastCharacterStart(text));   // the last character only

    commitEdit();   // an edit still waiting for the pause is its own step
    const nlohmann::json before = committed_;
    const std::size_t undoSize = undo_.size();
    QString imported, failed, checkList;
    int checkCount = 0;
    for (GamePart part : parts) {
        const auto info = std::ranges::find_if(kGameParts, [part](const auto& p) { return p.first == static_cast<int>(part); });
        const QString tab = info->second.tab;
        // A log the importer does not expect (another folder's, an old one) must not take the app down: that part is
        // left out with the reason.
        PartImport r;
        try {
            r = importPart(part, text);
        } catch (const std::exception& e) {
            r = {};
            r.failure = QString("could not read this part of the log (%1). Check the game folder.").arg(e.what());
        } catch (...) {
            r = {};
            r.failure = "could not read this part of the log. Check the game folder.";
        }
        if (r.done.isEmpty()) {
            failed += "<li><b>" + tab + ":</b> " + r.failure.toHtmlEscaped() + "</li>";
            continue;
        }
        imported += "<li><b>" + tab + ":</b> " + r.done.join(", ").toHtmlEscaped() + "</li>";
        showImportBanner(part, r.checks);
        for (const QString& c : r.checks) checkList += "<li>" + tab + ": " + c.toHtmlEscaped() + "</li>";
        checkCount += static_cast<int>(r.checks.size());
    }
    // All the ticked parts are one undo step.
    if (before != committed_) {
        undo_.resize(undoSize);
        undo_.push_back(before);
        redo_.clear();
        setDirty(true);
    }
    updateHistoryActions();

    QString message;
    if (checkCount > 0)
        message += QString("<p style='color:#e05555; font-size:large'><b>Check the import before trusting the DPS (%1 item%2):"
                           "</b></p><ul style='color:#e05555'><b>%3</b></ul>")
                       .arg(checkCount)
                       .arg(checkCount == 1 ? "" : "s")
                       .arg(checkList);
    if (!imported.isEmpty()) message += "<p>Imported:</p><ul>" + imported + "</ul>";
    if (!failed.isEmpty()) message += "<p>Not imported:</p><ul>" + failed + "</ul>";
    if (start > 0)
        message += QString("<p>The game's log is %1 GB; only its last 256 MB (the latest logins) was read. If a part is "
                           "missing, log in again and import, or delete UE_game.log while the game is closed.</p>")
                       .arg(static_cast<double>(size) / (1LL << 30), 0, 'f', 1);
    if (checkCount > 0) message += "<p>The checks stay on their tabs in red until you dismiss them.</p>";
    QMessageBox result(checkCount > 0 || imported.isEmpty() ? QMessageBox::Warning : QMessageBox::Information, title,
                       QString(), QMessageBox::Ok, this);
    result.setTextFormat(Qt::RichText);
    result.setText(message);
    if (checkCount > 0) result.button(QMessageBox::Ok)->setText("I'll check them");
    result.exec();
}

// The last import's checks on a tab, in red, until dismissed; none hides the banner.
void MainWindow::showImportBanner(GamePart part, const QStringList& checks) {
    QLabel* banner = importBanners_[part];
    if (!banner) return;
    QString list;
    for (const QString& c : checks) list += "<li>" + c.toHtmlEscaped() + "</li>";
    banner->setText("<b>Check the import:</b><ul style='margin:0'>" + list + "</ul>");
    banner->parentWidget()->setVisible(!checks.isEmpty());
}

// An editor with room above it for its import checks.
QWidget* MainWindow::withBanner(QWidget* editor, GamePart part) {
    auto* page = new QWidget;
    auto* layout = new QVBoxLayout(page);
    layout->setContentsMargins(0, 0, 0, 0);
    // The last import's checks, until dismissed.
    auto* banner = new QFrame;
    banner->setStyleSheet("QFrame { background: #5a1e1e; border: 2px solid #e05555; border-radius: 4px; } "
                          "QLabel { color: #ffd6d6; border: none; background: transparent; }");
    auto* bannerRow = new QHBoxLayout(banner);
    bannerRow->setContentsMargins(8, 6, 8, 6);
    auto* text = new QLabel;
    text->setWordWrap(true);
    text->setTextFormat(Qt::RichText);
    bannerRow->addWidget(text, 1);
    auto* dismiss = new QPushButton("Dismiss");
    connect(dismiss, &QPushButton::clicked, banner, &QWidget::hide);
    bannerRow->addWidget(dismiss, 0, Qt::AlignTop);
    banner->hide();
    importBanners_[part] = text;
    auto* bannerHolder = new QHBoxLayout;
    bannerHolder->setContentsMargins(6, 6, 6, 0);
    bannerHolder->addWidget(banner);
    layout->addLayout(bannerHolder);
    layout->addWidget(editor, 1);
    return page;
}

void MainWindow::openBuild() {
    if (!confirmDiscard()) return;
    const QString start = buildPath_.isEmpty() ? QDir(dataDir_).filePath("builds") : QFileInfo(buildPath_).path();
    const QString path = QFileDialog::getOpenFileName(this, "Open build", start, "Build files (*.json)");
    if (!path.isEmpty()) loadBuildPath(path);
}

void MainWindow::loadBuildPath(const QString& path) {
    nlohmann::json build;
    try {
        build = readJsonFile(path);
    } catch (const std::exception& e) {
        QMessageBox::warning(this, "Open build", "Could not read the build file:\n" + QString::fromUtf8(e.what()));
        return;
    }
    buildPath_ = path;
    setBuild(std::move(build));
    addRecent(path);
}

bool MainWindow::saveBuild() {
    if (buildPath_.isEmpty()) return saveBuildAs();
    std::ofstream out(std::filesystem::path(buildPath_.toStdWString()));
    if (!out) {
        QMessageBox::warning(this, "Save build", "Could not write " + buildPath_);
        return false;
    }
    out << build_.dump(1) << '\n';
    saved_ = build_;
    setDirty(false);
    addRecent(buildPath_);
    return true;
}

bool MainWindow::saveBuildAs() {
    const QString start = buildPath_.isEmpty() ? QDir(dataDir_).filePath("builds/new_build.json") : buildPath_;
    const QString path = QFileDialog::getSaveFileName(this, "Save build", start, "Build files (*.json)");
    if (path.isEmpty()) return false;
    buildPath_ = path;
    return saveBuild();
}

void MainWindow::setBuild(nlohmann::json build, bool keepHistory) {
    if (keepHistory) commitEdit();   // an edit still waiting for the pause is its own step
    // A new or opened build: the last import's checks no longer apply.
    if (!keepHistory)
        for (auto& [part, banner] : importBanners_)
            if (banner) banner->parentWidget()->hide();
    const nlohmann::json before = committed_;
    applyBuild(std::move(build));
    if (keepHistory) {
        if (before != committed_) {
            undo_.push_back(before);
            redo_.clear();
        }
    } else {
        undo_.clear();
        redo_.clear();
        saved_ = build_;
        setDirty(false);
    }
    updateHistoryActions();
}

void MainWindow::applyBuild(nlohmann::json build, bool keepView) {
    recalcTimer_->stop();
    rebuildPending_ = false;
    build_ = std::move(build);
    loaded_ = true;
    // What the tabs write while loading (trait nodes, memory lines) is part of the build, not an edit.
    const bool wasUpdating = updating_;
    updating_ = true;
    if (heroEditor_) heroEditor_->setBuild(&build_);
    if (talentEditor_) talentEditor_->setBuild(&build_);
    if (slateEditor_) slateEditor_->setBuild(&build_, keepView);
    if (pactEditor_) pactEditor_->setBuild(&build_);
    if (followerEditor_) followerEditor_->setBuild(&build_, keepView);
    if (skillsEditor_) skillsEditor_->setBuild(&build_, keepView);
    if (gearEditor_) gearEditor_->setBuild(&build_, keepView);
    // The Gear tab mirrors the worn items to "items" on loading; an item that replaces the main skill then fills slot 1.
    if (skillsEditor_ && SkillsEditor::applyGrantedMain(build_, data_.skills)) skillsEditor_->setBuild(&build_, keepView);
    if (upgrades_) upgrades_->setBuild(&build_);
    updating_ = wasUpdating;
    recalculate();
    rebuildConfigPanel();
    committed_ = build_;
}

void MainWindow::commitEdit() {
    if (!loaded_ || build_ == committed_) return;
    constexpr std::size_t kSteps = 100;
    undo_.push_back(std::move(committed_));
    if (undo_.size() > kSteps) undo_.erase(undo_.begin());
    redo_.clear();
    committed_ = build_;
    updateHistoryActions();
}

void MainWindow::undoRedo(bool redo) {
    if (!loaded_) return;
    commitEdit();   // the change still waiting for the pause is the one undone
    std::vector<nlohmann::json>& from = redo ? redo_ : undo_;
    std::vector<nlohmann::json>& to = redo ? undo_ : redo_;
    if (from.empty()) return;
    to.push_back(committed_);
    nlohmann::json target = std::move(from.back());
    from.pop_back();
    applyBuild(std::move(target), true);   // each tab keeps what is selected in it
    if (upgrades_) upgrades_->buildChanged();
    setDirty(build_ != saved_);
    updateHistoryActions();
}

void MainWindow::updateHistoryActions() {
    if (undoAction_) undoAction_->setEnabled(!undo_.empty() || (loaded_ && build_ != committed_));
    if (redoAction_) redoAction_->setEnabled(!redo_.empty());
}

void MainWindow::addRecent(const QString& path) {
    QSettings settings;
    QStringList list = settings.value("recentBuilds").toStringList();
    const QString full = QFileInfo(path).absoluteFilePath();
    list.removeAll(full);
    list.prepend(full);
    while (list.size() > 10) list.removeLast();
    settings.setValue("recentBuilds", list);
}

// Builds that no longer exist are dropped from the list.
void MainWindow::fillRecentMenu() {
    recentMenu_->clear();
    QSettings settings;
    QStringList list = settings.value("recentBuilds").toStringList();
    list.erase(std::remove_if(list.begin(), list.end(), [](const QString& p) { return !QFileInfo::exists(p); }), list.end());
    settings.setValue("recentBuilds", list);
    if (list.isEmpty()) recentMenu_->addAction("(no recent builds)")->setEnabled(false);
    for (const QString& path : list) {
        QAction* a = recentMenu_->addAction(QFileInfo(path).fileName());
        a->setToolTip(QDir::toNativeSeparators(path));
        connect(a, &QAction::triggered, this, [this, path] {
            if (confirmDiscard()) loadBuildPath(path);
        });
    }
    recentMenu_->setToolTipsVisible(true);
    if (!list.isEmpty()) {
        recentMenu_->addSeparator();
        connect(recentMenu_->addAction("Clear list"), &QAction::triggered, this, [] { QSettings().remove("recentBuilds"); });
    }
}

void MainWindow::writeAutosave() {
    if (!loaded_ || !dirty_) return;
    const QString path = autosavePath();
    QDir().mkpath(QFileInfo(path).path());
    const nlohmann::json out = {{"path", buildPath_.toStdString()},
                                {"time", QDateTime::currentDateTime().toString(Qt::ISODate).toStdString()},
                                {"build", build_}};
    QFile file(path);
    if (file.open(QIODevice::WriteOnly | QIODevice::Truncate)) file.write(QByteArray::fromStdString(out.dump()));
}

void MainWindow::removeAutosave() { QFile::remove(autosavePath()); }

// The last run ended with unsaved changes (it crashed or was killed): offer them back.
void MainWindow::offerRecovery(const nlohmann::json& autosave) {
    const QString path = QString::fromStdString(autosave.value("path", ""));
    const QString name = path.isEmpty() ? "an unsaved build" : QFileInfo(path).fileName();
    const QDateTime time = QDateTime::fromString(QString::fromStdString(autosave.value("time", "")), Qt::ISODate);
    // Dev: TOB_UITEST_RECOVER answers yes, for the UI test.
    const auto answer = qEnvironmentVariableIsSet("TOB_UITEST_RECOVER") ? QMessageBox::Yes : QMessageBox::question(
        this, "Recover unsaved changes",
        QString("TorchOfBuilding closed with unsaved changes to %1 (autosaved %2).\n\nRecover them?")
            .arg(name, time.isValid() ? QLocale().toString(time, QLocale::ShortFormat) : "earlier"),
        QMessageBox::Yes | QMessageBox::No, QMessageBox::Yes);
    if (answer != QMessageBox::Yes) return;   // opening the start build (a clean one) already removed the file
    buildPath_ = path;
    setBuild(autosave["build"]);
    setDirty(true);
    writeAutosave();
}

void MainWindow::setDirty(bool dirty) {
    dirty_ = dirty;
    if (!dirty) removeAutosave();
    const QString name = buildPath_.isEmpty() ? "Untitled build" : QFileInfo(buildPath_).fileName();
    setWindowTitle(name + (dirty ? " *" : "") + " - TorchOfBuilding " TOB_VERSION);
}

// Skill and gear edits can add or remove conditions, so they also rebuild the config panel. Config
// edits only recalculate, so the box being edited keeps its focus.
// Trait changes can add or remove supports a trait grants (Clockwork Core), and Prophecy of Revelation changes the 4th
// talent page's talents.
void MainWindow::heroChanged() {
    if (SkillsEditor::applyTraitSupports(build_, data_.skills, data_.traits)) skillsEditor_->setBuild(&build_);
    talentEditor_->traitsChanged();
    buildEdited(true);
}

void MainWindow::buildEdited(bool linesChanged) {
    if (updating_) return;
    setDirty(true);
    if (upgrades_) upgrades_->buildChanged();
    rebuildPending_ = rebuildPending_ || linesChanged;
    recalcTimer_->start();
    if (undoAction_) undoAction_->setEnabled(true);
}

void MainWindow::setConfigFlag(const std::string& name, bool on) {
    nlohmann::json& cfg = build_["config"];
    removeString(cfg["flags"], name);
    removeString(cfg["flags_off"], name);
    cfg[on ? "flags" : "flags_off"].push_back(name);
    if (cfg["flags_off"].empty()) cfg.erase("flags_off");
    buildEdited(false);
}

void MainWindow::setConfigVar(const std::string& name, double value) {
    nlohmann::json& vars = build_["config"]["vars"];
    if (value >= 0.0) vars[name] = value;
    else vars.erase(name);
    buildEdited(false);
}

void MainWindow::setEnemy() {
    if (updating_) return;
    build_["config"]["enemy"] = {{"resistance", enemyRes_->value()},
                                 {"armor_physical", armorPhys_->value()},
                                 {"armor_non_physical", armorNonPhys_->value()}};
    buildEdited(false);
}

// Lists the flags and values this build's modifiers and the engine check, like Path of Building's
// configuration tab, with their current state in the build: those the last recalculation read. Uses the state it
// loaded, so call it after recalculate().
void MainWindow::rebuildConfigPanel() {
    updating_ = true;
    while (flagsForm_->rowCount() > 0) flagsForm_->removeRow(0);
    while (varsForm_->rowCount() > 0) varsForm_->removeRow(0);
    const BuildState& base = state_;
    enemyRes_->setValue(base.enemy.resistance);
    armorPhys_->setValue(base.enemy.armorPhysical);
    armorNonPhys_->setValue(base.enemy.armorNonPhysical);
    QStringList extra, shown;
    for (const auto& l : build_.value("extra_lines", nlohmann::json::array())) extra << QString::fromStdString(l.get<std::string>());
    for (const QString& l : extraLines_->toPlainText().split('\n'))
        if (!l.trimmed().isEmpty()) shown << l.trimmed();
    if (shown != extra) extraLines_->setPlainText(extra.join('\n'));   // leaves the box alone while typing

    std::set<std::string> flagNames, varNames(std::begin(kEngineVars), std::end(kEngineVars));
    for (const auto& [name, on] : base.config.flags) flagNames.insert(name);
    for (const auto& [name, v] : base.config.vars) varNames.insert(name);
    for (const Mod& m : base.mods.mods()) {
        for (const Condition& c : m.conditions) {
            if (!c.flag.empty()) flagNames.insert(c.flag);
            if (!c.var.empty()) varNames.insert(c.var);
        }
        if (m.per) varNames.insert(m.per->var);
    }
    for (const auto& part : base.main.attackComponents) flagNames.insert("exclude " + part.name);
    // Thea's Divine Realm: whether the player stands in it (owner: builds do either).
    for (const Mod& m : base.mods.mods())
        if (m.stat == "DivineRealm") flagNames.insert("inside divine realm");
        else if (m.stat == "DanceStep") flagNames.insert("eternal sleep");
        else if (m.stat == "IllOmen") flagNames.insert("ill omen");   // off: the dummy's infinite life never stacks it
        else if (m.stat == "DepravityTrueDamage") flagNames.insert("onset of depravity");   // Thea: off, never on the dummy
        else if (m.stat == "SacrificialPawn") flagNames.insert("sacrificial pawn");         // Thea: on with Desecration
        else if (m.stat == "InflictDesecration") varNames.insert("desecration stacks");     // Thea: at its max unless set
        else if (m.stat == "BerserkSource") flagNames.insert("always berserk");   // Anger: Berserk alone, no build-up (owner)
        else if (m.stat == "SpacetimeDictator") flagNames.insert("stasis vault active");   // Youga's trait skills (Projectiles.cpp)
        else if (m.stat == "PurgatorySource") varNames.insert("purgatory uptime");   // Gemma's Purgatory, worked out unless set (%)
        else if (m.stat == "FrostfireCasts") varNames.insert("frostfire rampage uptime");   // Gemma's Frostfire Rampage, worked out unless set (%)
        else if (m.stat == "BardSong") flagNames.insert("loud song");   // Selena: Bard unless set (Speed.cpp bardSong)
        else if (m.stat == "TideSource") flagNames.insert({"on the tide", "enemy on the tide"});   // on unless set (load/Skills.cpp)
        else if (m.stat == "ElectrifySource") varNames.insert("electrify stacks");
        else if (m.stat == "DesperationStacks") varNames.insert("no guard stacks lost");   // Rosa: Desperation's max channeled stacks
        else if (m.stat == "HolyDomainSource") {   // Rosa: the Domain up and Murderous Intent at max unless set (HolyDomain.cpp)
            flagNames.insert({"inside the holy domain", "entered or left the holy domain recently"});
            varNames.insert({"murderous intent", "improvision stacks"});
        }   // Erika: held at max unless set (Context.cpp)
        else if (m.stat == "SpacetimeConqueror") {   // and Chains.cpp: linked, and how many enemies are
            flagNames.insert("chains of enslavement linked");
            varNames.insert("chains linked enemies");
        }
        else if (m.stat == "MysticMercurySource") {
            // Rosa | Unsullied Blade (owner, 2026-10-31): Realm of Mercury's share of the time (%), worked out unless set,
            // and the base Max Mercury Pts it is worked out from.
            varNames.insert("realm of mercury uptime");
            varNames.insert("max mercury pts");
        }
    flagNames.insert("damage cap");   // the game's 15T a second; off shows uncapped DPS
    // Nearby (6 m) and Proximity (4 m): the player is assumed that close to the dummy unless one is ticked (owner).
    flagNames.insert("not nearby the enemy");
    flagNames.insert("not in proximity of the enemy");
    if (base.mobility) flagNames.insert("used mobility skill recently");   // casts the equipped Mobility Skill
    flagNames.insert("damage cap per window");   // with "damage cap": 3T in every 0.2 s window instead of the average

    // Only what the last calculation read: a line whose skill, tags or other conditions rule it out asks for nothing.
    panelReads_ = configReads_;
    for (const std::string& name : flagNames) {
        if (kDerivedFlags.contains(name) || !configReads_.contains(name)) continue;
        auto* box = new QCheckBox(QString::fromStdString(name));
        box->setChecked(base.config.flag(name));
        flagsForm_->addRow(box);
        connect(box, &QCheckBox::toggled, this, [this, name](bool on) { setConfigFlag(name, on); });
    }
    const nlohmann::json vars = build_.value("config", nlohmann::json::object()).value("vars", nlohmann::json::object());
    for (const std::string& name : varNames) {
        if (kDerivedVars.contains(name) || name.find(" + ") != std::string::npos || !configReads_.contains(name)) continue;
        // Values set in the build file; everything else shows "auto".
        auto* spin = autoSpin(vars.contains(name) ? vars[name].get<double>() : base.config.var(name).value_or(-1.0));
        varsForm_->addRow(QString::fromStdString(name), spin);
        connect(spin, &QDoubleSpinBox::valueChanged, this, [this, name](double v) { setConfigVar(name, v); });
    }
    updating_ = false;
}

void MainWindow::recalculate() {
    if (!loaded_) return;
    configReads_.clear();
    {
        const ConfigReadLog log(configReads_);
        calculateBuild();
    }
    if (configReads_ != panelReads_) rebuildConfigPanel();
}

void MainWindow::addAnalysisTabs(QTabWidget* tabs) {
    upgrades_ = new UpgradesPage(data_);
    tabs->addTab(upgrades_, "Upgrades");
    dummy_ = new DummyPage;
    connect(dummy_, &DummyPage::advancedRequested, this, &MainWindow::openAdvancedDummy);
    dummy_->setObjectName("dummyPage");
    tabs->addTab(dummy_, "Dummy");
}

// The Advanced Dummy (owner, 2026-11-09): the Dummy tab's page with the start (Pre-buffed or Cold Start) and the timeline,
// in a window of its own that follows the build as the tab does.
void MainWindow::openAdvancedDummy() {
    if (!advancedDummy_) {
        auto* window = new QDialog(this);
        window->setWindowTitle("Advanced Dummy");
        window->setObjectName("advancedDummy");
        window->setModal(false);
        window->resize(760, 980);
        auto* layout = new QVBoxLayout(window);
        auto* scroll = new QScrollArea;
        scroll->setWidgetResizable(true);
        scroll->setFrameShape(QFrame::NoFrame);
        advancedDummy_ = new DummyPage(true);
        advancedDummy_->setObjectName("advancedDummyPage");
        scroll->setWidget(advancedDummy_);
        layout->addWidget(scroll);
        recalculate();   // fills it, as the tab
    }
    auto* window = qobject_cast<QDialog*>(advancedDummy_->window());
    if (window) {
        window->show();
        window->raise();
        window->activateWindow();
    }
}

void MainWindow::calculateBuild() {
    SkillDpsResult r;
    QElapsedTimer clock;
    clock.start();
    try {
        state_ = loadBuild(data_, build_);
        if (skillsEditor_) skillsEditor_->setSkillLevels(state_.skillLevels);
        r = calculateMainSkillDps(state_);
        statusBar()->showMessage(QString("Recalculated in %1 ms").arg(clock.elapsed()));
    } catch (const std::exception& e) {
        output_->setHtml("<h2>Calculation failed</h2><p>" + html(e.what()) + "</p>");
        dpsRows_->clear();
        dpsSkill_->hide();
        sheet_->clear();
        calcs_->clear();
        dummy_->setResults({});
        return;
    }
    if (state_.main.name.empty()) {
        output_->setHtml("<h2>No main skill</h2><p>Pick a main skill on the <i>Skills</i> tab.</p>");
        dpsRows_->clear();
        dpsSkill_->hide();
        defences_->setDefences(calculateDefences(state_));
        defenceStats_->clear();
        sheet_->clear();
        calcs_->clear();
        dummy_->setResults({});
        linesStale_ = true;
        if (lines_->isVisible()) showLines();
        return;
    }

    int unsupported = 0;
    for (const LineReport& l : state_.lines) unsupported += l.ok ? 0 : 1;

    QString out;
    // Styled like the Sheet tab: a muted caption, the headline number, and rounded-looking rows of the window's card
    // colour (QTextBrowser takes table colours, not CSS radii).
    const QPalette pal = QApplication::palette();
    auto mixed = [&pal](double t) {
        const QColor a = pal.color(QPalette::Base), b = pal.color(QPalette::Text);
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                a.blueF() + (b.blueF() - a.blueF()) * t).name();
    };
    const QString card = mixed(0.07), muted = mixed(0.55);
    // Full DPS: the main skill and the skills ticked "Full DPS" on the Skills tab.
    FullDpsResult full;
    try {
        full = calculateFullDps(data_, build_, &r);
    } catch (const std::exception&) {
        full = {};
    }
    // The skills listed and pickable: each Full DPS part, and after one that triggers Burst (Anger), Burst as a skill of
    // its own (owner, 2026-11-09), its DPS taken out of that part's.
    struct Entry {
        QString label;
        double dps;
        SkillDpsResult result;
    };
    std::vector<Entry> entries;
    auto addEntry = [&entries](const QString& label, double dps, const SkillDpsResult& result) {
        entries.push_back({label, dps, result});
        // Burst (Anger) and the Seething Spirit (Seething Silhouette): skills of their own (owner, 2026-11-09).
        const std::size_t at = entries.size() - 1;
        for (const auto& [name, extra] : {std::pair{"Burst", result.burst}, std::pair{"Seething Spirit", result.seethingSpirit}})
            if (extra) {
                entries[at].dps -= extra->dps;
                const QString casts = extra == result.seethingSpirit && !result.seethingSpiritSkill.empty()
                                          ? QString(": %1").arg(QString::fromStdString(result.seethingSpiritSkill))
                                          : QString();
                entries.push_back({QString("%1%2 (Berserk %3% of the time)").arg(name, casts).arg(result.berserkUptime * 100.0, 0, 'f', 0),
                                   extra->dps, *extra});
            }
    };
    if (full.parts.empty()) addEntry(QString::fromStdString(state_.main.name), r.dps, r);
    for (const FullDpsPart& part : full.parts)
        addEntry(QString::fromStdString(part.skill) + (part.main ? " (main skill)" : ""), part.dps, part.result);
    const bool withOthers = entries.size() > 1;
    if (withOthers) {
        out += QString("<p style='color:%1; font-size:large; margin-bottom:0'>Full DPS (%2 skills)</p>").arg(muted).arg(entries.size());
        out += QString("<p style='font-size:xx-large; font-weight:bold; margin-top:2px'>%1 <span style='color:%2; "
                       "font-size:large'>DPS</span></p>").arg(shortNumber(full.parts.empty() ? r.dps : full.dps), muted);
    } else {
        out += QString("<p style='color:%1; font-size:large; margin-bottom:0'>%2</p>").arg(muted, html(state_.main.name));
        out += QString("<p style='font-size:xx-large; font-weight:bold; margin-top:2px'>%1 <span style='color:%2; "
                       "font-size:large'>DPS</span></p>").arg(shortNumber(r.dps), muted);
    }
    if (unsupported > 0)
        out += QString("<p style='color:#e05555'>%1 affixes are not supported yet and were left out; see the "
                       "<i>Affixes</i> tab.</p>").arg(unsupported);

    if (withOthers) {
        out += "<table width='100%' cellspacing='3' cellpadding='6'>";
        for (const Entry& e : entries)
            out += "<tr><td bgcolor='" + card + "'><table width='100%' cellspacing='0' cellpadding='0'><tr><td>" + e.label.toHtmlEscaped() +
                   "</td><td align='right'><b>" + shortNumber(e.dps) + "</b></td></tr></table></td></tr>";
        out += "</table>";
    }
    output_->setHtml(out);
    defences_->setDefences(r.defences);

    // Defences under the orbs, in the same rows.
    const Defences& d = r.defences;
    QString def = "<table width='100%' cellspacing='3' cellpadding='6'>";
    auto defRow = [&def, &card](const QString& name, const QString& value) {
        def += "<tr><td bgcolor='" + card + "'><table width='100%' cellspacing='0' cellpadding='0'><tr><td>" + name +
               "</td><td align='right'><b>" + value + "</b></td></tr></table></td></tr>";
    };
    auto pct = [](double v, int digits = 1) { return QString::number(v, 'f', digits) + " %"; };
    defRow("Armor", QString("%1 <span style='color:%2'>(%3 Physical, %4 other)</span>")
                        .arg(QString::number(std::llround(d.armor)), muted, pct(d.armorReduction * 100.0),
                             pct(d.armorReductionNonPhysical * 100.0)));
    defRow("Evasion", QString("%1 <span style='color:%2'>(%3 attacks, %4 spells)</span>")
                          .arg(QString::number(std::llround(d.evasion)), muted, pct(d.evadeChance * 100.0),
                               pct(d.spellEvadeChance * 100.0)));
    if (d.avoidChance > 0) defRow("Chance to avoid damage", pct(d.avoidChance * 100.0, 0));
    // Resistances as in game: what applies, then the max; red when the lines fall short of the max.
    auto resistance = [&](const QString& name, const Defences::Resistance& res) {
        QString shown = pct(res.effective, 0);
        if (res.effective < res.max) shown = "<span style='color:#e05555'>" + shown + "</span>";
        defRow(name + " Resistance", QString("%1 <span style='color:%2'>/ %3 max</span>").arg(shown, muted, pct(res.max, 0)));
    };
    resistance("Fire", d.fire);
    resistance("Cold", d.cold);
    resistance("Lightning", d.lightning);
    resistance("Erosion", d.erosion);
    defRow("Block chance", QString("%1 Attack, %2 Spell").arg(pct(d.attackBlock, 0), pct(d.spellBlock, 0)));
    defRow("Block ratio", pct(d.blockRatio, 0));
    // Regain, and what Twinblade Onslaught turns into Restoration Over Time in place of dual wielding's Attack Block.
    auto regain = [&](const QString& name, double onHit, double interval, double asRestoration) {   // % of missing
        if (onHit <= 0.0 && asRestoration <= 0.0) return;
        QString shown = QString("%1 <span style='color:%2'>every %3 s</span>").arg(pct(onHit), muted, QString::number(interval, 'f', 2));
        if (asRestoration > 0.0)
            shown += QString(" <span style='color:%1'>+ %2 of missing over %3 s (Restoration Over Time)</span>")
                         .arg(muted, pct(asRestoration), QString::number(d.regainRestorationSeconds, 'g', 3));
        defRow(name, shown);
    };
    regain("Life Regain", d.lifeRegain, d.lifeRegainInterval, d.lifeRegainAsRestoration);
    regain("Shield Regain", d.shieldRegain, d.shieldRegainInterval, d.shieldRegainAsRestoration);
    if (d.lifeRegenPerSecond > 0.0)
        defRow("Life Regeneration", QString("%1 <span style='color:%2'>a second (%3 of Max Life)</span>")
                                        .arg(QString::number(d.lifeRegenPerSecond, 'f', 1), muted,
                                             pct(d.maxLife > 0.0 ? d.lifeRegenPerSecond / d.maxLife * 100.0 : 0.0)));
    def += "</table>";
    // Effective HP by incoming damage type (Defence.h): the biggest hit survived, the average over many attack or
    // spell hits, and damage over time.
    const QLocale numbers(QLocale::English);
    auto whole = [&numbers](double v) { return std::isfinite(v) ? numbers.toString(std::llround(v)) : QString("-"); };
    def += QString("<p style='color:%1; margin:6px 3px 0 3px'>Effective HP: pool %2 (unsealed Life, Energy Shield and "
                   "Mana taken first)</p>").arg(muted, whole(d.ehpPool));
    def += "<table width='100%' cellspacing='3' cellpadding='5'><tr style='color:" + muted +
           "'><td></td><td align='right'>Max hit</td><td align='right'>Attacks</td><td align='right'>Spells</td>"
           "<td align='right'>DoT</td></tr>";
    for (const auto& [name, e] : {std::pair{"Physical", d.physicalEhp}, {"Fire", d.fireEhp}, {"Cold", d.coldEhp},
                                  {"Lightning", d.lightningEhp}, {"Erosion", d.erosionEhp}})
        def += "<tr bgcolor='" + card + "'><td>" + QString(name) + "</td><td align='right'><b>" + whole(e.maxHit) +
               "</b></td><td align='right'>" + whole(e.attackEhp) + "</td><td align='right'>" + whole(e.spellEhp) +
               "</td><td align='right'>" + whole(e.dotEhp) + "</td></tr>";
    def += "</table>";
    defenceStats_->setHtml(def);

    // The skills the Sheet and Calcs can show; the picked one stays picked when it is still there.
    const QString picked = sheetSkill_->currentText();
    detailResults_.clear();
    for (const Entry& e : entries) detailResults_.emplace_back(e.label, e.result);
    {   // the Dummy tab: the main skill, or each Full DPS part
        std::vector<SkillDpsResult> skills;
        if (full.parts.empty()) skills.push_back(r);
        for (const FullDpsPart& part : full.parts) skills.push_back(part.result);
        dummy_->setBuild(&data_, build_);
        if (advancedDummy_) {
            advancedDummy_->setBuild(&data_, build_);
            advancedDummy_->setResults(skills);
        }
        dummy_->setResults(std::move(skills));
    }
    {
        const QSignalBlocker a(sheetSkill_), b(calcsSkill_), c(dpsSkill_);
        for (QComboBox* picker : {sheetSkill_, calcsSkill_, dpsSkill_}) {
            picker->clear();
            for (const auto& entry : detailResults_) picker->addItem(entry.first);
        }
        // The picked skill stays picked; at first the highest-DPS one (owner, 2026-11-01: the main skill may not be
        // the build's damage).
        int at = sheetSkill_->findText(picked);
        if (at < 0) {
            at = 0;
            for (std::size_t i = 1; i < detailResults_.size(); ++i)
                if (detailResults_[i].second.dps > detailResults_[at].second.dps) at = static_cast<int>(i);
        }
        for (QComboBox* picker : {sheetSkill_, calcsSkill_, dpsSkill_}) {
            picker->setCurrentIndex(at);
            picker->setVisible(detailResults_.size() > 1);
        }
    }
    showSkillDetails();
    linesStale_ = true;
    if (lines_->isVisible()) showLines();
}

// The DPS panel's rows for the skill picked above them (the main skill alone, or a Full DPS skill).
void MainWindow::showDpsRows(const SkillDpsResult& shown) {
    const QPalette pal = QApplication::palette();
    auto mixed = [&pal](double t) {
        const QColor a = pal.color(QPalette::Base), b = pal.color(QPalette::Text);
        return QColor::fromRgbF(a.redF() + (b.redF() - a.redF()) * t, a.greenF() + (b.greenF() - a.greenF()) * t,
                                a.blueF() + (b.blueF() - a.blueF()) * t).name();
    };
    const QString card = mixed(0.07), muted = mixed(0.55);
    QString out;
    out += "<table width='100%' cellspacing='3' cellpadding='6'>";
    auto row = [&out, &card](const QString& name, const QString& value) {
        // One box per row: name and value in a table inside it.
        out += "<tr><td bgcolor='" + card + "'><table width='100%' cellspacing='0' cellpadding='0'><tr><td>" + name +
               "</td><td align='right'><b>" + value + "</b></td></tr></table></td></tr>";
    };
    if (shown.uncappedDps > shown.dps)
        row("Uncapped DPS (damage cap is on)", shortNumber(shown.uncappedDps) +
                                                   (shown.cappedWindows > 0 ? QString(", %1% of windows capped").arg(shown.cappedWindows * 100.0, 0, 'f', 0)
                                                                        : QString()));
    row("Hit DPS", shortNumber(shown.hitDps));
    for (const AilmentDps& a : shown.ailments)
        row(QString::fromStdString(a.name) + " DPS", shortNumber(a.dps) + QString(" (%1 stacks)").arg(a.stacks, 0, 'f', 2));
    if (shown.reapingDps > 0) row("Reaping DPS", shortNumber(shown.reapingDps));
    if (shown.explosionDps > 0) row("Explosion DPS", shortNumber(shown.explosionDps));
    if (shown.rippleDps > 0) row("Spell Ripple DPS", shortNumber(shown.rippleDps));
    if (shown.realmUptime > 0) row("Realm of Mercury uptime", QString::number(shown.realmUptime * 100.0, 'f', 0) + " %");
    if (shown.baptismDps > 0) row("Mercury Baptism DPS", shortNumber(shown.baptismDps));
    if (shown.deteriorationDps > 0) row("Deterioration DPS", shortNumber(shown.deteriorationDps));
    // Not on the dummy (infinite life): a prediction for an Elite, in the DPS above only with Config "ill omen".
    if (shown.depravityDps > 0)
        row(state_.config.flag("onset of depravity") ? "Onset of Depravity DPS" : "Predicted Onset of Depravity DPS (not on dummy)",
            shortNumber(shown.depravityDps));
    if (shown.illOmenDps > 0)
        row(state_.config.flag("ill omen") ? "Ill Omen DPS" : "Predicted Ill Omen DPS (not on dummy)", shortNumber(shown.illOmenDps));
    row("Average hit", shortNumber(shown.averageHit));
    row("Casts / attacks per second", QString::number(shown.castsPerSecond, 'f', 3));
    row("Hits per cast", QString::number(shown.hitsPerCast, 'f', 2));
    if (shown.tangles > 1) row("Tangles", QString::number(shown.tangles, 'f', 0));
    if (shown.blurRating > 0)
        row("Average Blur Rating", QString::number(shown.blurRating, 'f', 1) +
                                       QString(shown.blurRefreshed ? " (refreshed every %1 s)" : " (Blur ends every %1 s)")
                                           .arg(shown.blurCycle, 0, 'g', 3));
    row("Crit chance", QString::number(shown.critChance * 100.0, 'f', 2) + " %");
    row("Crit multiplier", QString::number(shown.critMultiplier * 100.0, 'f', 1) + " %");
    if (shown.spellBurstsPerSecond > 0)
        row("Spell Bursts per second", QString("%1 x %2 casts").arg(shown.spellBurstsPerSecond, 0, 'f', 3).arg(shown.spellBurstCasts));
    if (shown.multistrikeAttacks > 1) row("Attacks per Multistrike", QString::number(shown.multistrikeAttacks, 'f', 2));
    // Energy: character level and gear Energy, spent on unlocking support skill slots.
    const double energy = state_.config.var("energy").value_or(0.0);
    const double spent = state_.config.var("energy spent").value_or(0.0);
    const double remaining = state_.config.var("remaining energy").value_or(energy - spent);
    QString energyText = QString("%1 left (%2 of %3 on support slots)").arg(remaining).arg(spent).arg(energy);
    if (remaining < 0) energyText = "<span style='color:#e05555'>" + energyText + "</span>";
    row("Energy", energyText);
    skillsEditor_->setEnergy(energy, spent);
    out += "</table>";
    if (remaining < 0)
        out += "<p style='color:#e05555'>The support skill slots in use need more Energy than the character has. Set the "
               "character level (Talents tab) and each item's Energy (Gear tab).</p>";

    if (shown.components.size() > 1) {
        out += QString("<p style='color:%1; font-weight:bold'>Parts</p><table width='100%' cellspacing='3' cellpadding='6'>").arg(muted);
        for (const ComponentDps& c : shown.components)
            row(html(c.name) + (c.included ? "" : " (excluded)"), shortNumber(c.dps));
        out += "</table>";
    }
    out += QString("<p style='color:%1'>Stats and their sources are on the <i>Sheet</i> tab; the full calculation is on "
                   "<i>Calcs</i>.</p>").arg(muted);
    dpsRows_->setHtml(out);
}

void MainWindow::showSkillDetails() {
    const int at = sheetSkill_->currentIndex();
    if (at < 0 || at >= static_cast<int>(detailResults_.size())) return;
    const SkillDpsResult& r = detailResults_[at].second;
    showDpsRows(r);
    // Sheet: group > stat > source kind > source. Calcs: section > line. Rows the user opened stay open.
    std::vector<TreeNode> calcSections;
    for (const auto& [section, lines] : r.breakdown.sections) {
        TreeNode& node = calcSections.emplace_back(TreeNode{QString::fromStdString(section), {}, {}});
        // "Skill level 36: x4.116" -> name and value.
        static const QRegularExpression kFactor(R"(^(.*): (x[\d.]+)$)");
        // The engine writes big numbers as "3.868e+12"; Calcs shows them as the DPS panel does ("3.868T").
        static const QRegularExpression kExponent(R"(\b\d+(?:\.\d+)?e\+?\d+\b)");
        for (const std::string& line : lines) {
            QString text = QString::fromStdString(line);
            for (QRegularExpressionMatch e; (e = kExponent.match(text)).hasMatch();)
                text.replace(e.capturedStart(), e.capturedLength(), shortNumber(e.captured().toDouble()));
            const QRegularExpressionMatch m = kFactor.match(text);
            node.kids.push_back(m.hasMatch() ? TreeNode{m.captured(1), m.captured(2), {}} : TreeNode{text, {}, {}});
        }
    }
    // The hit and the DPS it adds up to first, the rest (sources, buffs) after.
    std::stable_sort(calcSections.begin(), calcSections.end(), [](const TreeNode& a, const TreeNode& b) {
        auto rank = [](const QString& s) { return s == "Hit" ? 0 : s == "DPS" ? 1 : 2; };
        return rank(a.text) < rank(b.text);
    });
    fillTree(calcs_, calcSections, {"Hit", "DPS"});
    filterTree(calcs_);
    std::vector<TreeNode> groups;
    // The first Overall DPS row is the skill's DPS: without Burst's, which is listed as a skill of its own (owner, 2026-11-09).
    bool total = true;
    for (const SheetStat& s : r.sheet) {
        const QString group = QString::fromStdString(s.group), name = QString::fromStdString(s.name);
        if (groups.empty() || groups.back().text != group) groups.push_back({group, {}, {}});
        QString value = QString::fromStdString(s.value);
        if (s.group == "Overall" && name.endsWith("DPS")) {
            value = shortNumber(total ? r.dps - (r.burst ? r.burst->dps : 0.0) - (r.seethingSpirit ? r.seethingSpirit->dps : 0.0) : value.toDouble());
            total = false;
        }
        groups.back().kids.push_back({name, value, nestSources(s.sources)});
    }
    fillTree(sheet_, groups, {});
    filterTree(sheet_);
}

void MainWindow::showLines() {
    linesStale_ = false;
    const int filter = lineFilter_->currentIndex();   // Unsupported, All, Used, No DPS effect
    const QString search = lineSearch_->text().trimmed();
    lines_->setRowCount(0);
    for (const LineReport& l : state_.lines) {
        const QString status = !l.ok ? "Unsupported" : l.inert ? "No DPS effect" : "Used";
        if (filter != 1 && status != lineFilter_->currentText()) continue;
        if (!search.isEmpty() && !QString::fromStdString(l.line).contains(search, Qt::CaseInsensitive) &&
            !QString::fromStdString(l.source).contains(search, Qt::CaseInsensitive) &&
            !QString::fromStdString(l.error).contains(search, Qt::CaseInsensitive))
            continue;
        const int row = lines_->rowCount();
        lines_->insertRow(row);
        auto* statusItem = new QTableWidgetItem(status);
        if (!l.ok) statusItem->setForeground(QColor(200, 50, 50));
        lines_->setItem(row, 0, statusItem);
        lines_->setItem(row, 1, new QTableWidgetItem(QString::fromStdString(l.source)));
        lines_->setItem(row, 2, new QTableWidgetItem(QString::fromStdString(l.line)));
        lines_->setItem(row, 3, new QTableWidgetItem(QString::fromStdString(l.error)));
    }
    lines_->resizeRowsToContents();
}
