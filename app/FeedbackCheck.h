#pragma once

#include <functional>

#include <QString>
#include <QStringList>

class QWidget;

// The window check's feedback part (FeedbackCheck.cpp): Report a bug and build sharing against a stand-in server.
void checkFeedback(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines);
