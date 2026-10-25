#include "Searchable.h"

#include <QAbstractItemView>
#include <QComboBox>
#include <QCompleter>
#include <QLineEdit>

void makeSearchable(QComboBox* box) {
    box->setEditable(true);
    box->setInsertPolicy(QComboBox::NoInsert);
    QCompleter* completer = box->completer();
    completer->setFilterMode(Qt::MatchContains);
    completer->setCaseSensitivity(Qt::CaseInsensitive);
    completer->setCompletionMode(QCompleter::PopupCompletion);
    completer->setMaxVisibleItems(15);
    completer->popup()->setTextElideMode(Qt::ElideNone);
    completer->popup()->setMinimumWidth(480);
    box->view()->setTextElideMode(Qt::ElideNone);
    box->view()->setMinimumWidth(480);
    box->lineEdit()->setPlaceholderText("Type to search...");
    // Full text on hover, for entries the box is too narrow to show; long entries show from their start.
    QObject::connect(box, &QComboBox::currentIndexChanged, box, [box](int index) {
        box->setToolTip(index >= 0 ? box->itemText(index) : QString());
        box->lineEdit()->setCursorPosition(0);
    });
    QObject::connect(box->lineEdit(), &QLineEdit::editingFinished, box, [box] {
        const QString chosen = box->currentIndex() >= 0 ? box->itemText(box->currentIndex()) : QString();
        if (box->currentText() != chosen) box->setEditText(chosen);
        box->lineEdit()->setCursorPosition(0);
    });
}
