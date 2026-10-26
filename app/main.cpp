#include "MainWindow.h"

#include <QApplication>
#include <QDir>
#include <QTabWidget>
#include <QTimer>
#include <QTreeWidget>

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    QApplication::setOrganizationName("TorchOfBuilding");
    QApplication::setApplicationName("TorchOfBuilding");
    MainWindow w;
    w.resize(1280, 800);
    w.show();
    // Dev: TOB_SHOT=<folder> saves the window once per results tab (Sheet with its first stats opened), then quits.
    if (const QString dir = qEnvironmentVariable("TOB_SHOT"); !dir.isEmpty()) {
        QTimer::singleShot(1500, &w, [&w, dir] {
            for (QTabWidget* tabs : w.findChildren<QTabWidget*>()) {
                if (tabs->count() == 0 || tabs->tabText(0) != "DPS") continue;
                for (int i = 0; i < tabs->count(); ++i) {
                    tabs->setCurrentIndex(i);
                    if (auto* tree = qobject_cast<QTreeWidget*>(tabs->currentWidget()); tree && tabs->tabText(i) == "Sheet")
                        for (int g = 1; g < tree->topLevelItemCount() && g < 2; ++g)
                            if (QTreeWidgetItem* stat = tree->topLevelItem(g)->child(0)) {
                                stat->setExpanded(true);
                                for (int k = 0; k < stat->childCount() && k < 2; ++k) stat->child(k)->setExpanded(true);
                            }
                    QApplication::processEvents();
                    w.grab().save(QDir(dir).filePath(QString("tab_%1.png").arg(tabs->tabText(i))));
                }
            }
            QApplication::quit();
        });
    }
    return QApplication::exec();
}
