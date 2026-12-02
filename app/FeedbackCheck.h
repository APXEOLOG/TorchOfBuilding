#pragma once

#include <functional>

#include <QString>
#include <QStringList>

class QWidget;

// The window check's feedback part (FeedbackCheck.cpp): Report a bug and build sharing against a stand-in server.
void checkFeedback(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines);

// The window check's updater part (UpdaterCheck.cpp): versions, a stand-in release, the hand-over and the resume.
void checkUpdates(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines);
