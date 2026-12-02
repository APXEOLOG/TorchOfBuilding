// The window check's feedback part (TOB_UITEST with TOB_FEEDBACK_URL=http://127.0.0.1:<port>): a stand-in for the
// Worker listens on that port, and the check sends a bug report through Help -> Report a bug and an opted-in build
// upload, then reads what arrived.
#include "FeedbackCheck.h"

#include "Feedback.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QDialog>
#include <QElapsedTimer>
#include <QLabel>
#include <QLineEdit>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QUrl>

#include <nlohmann/json.hpp>

namespace {

// Just enough HTTP for the app's POSTs: one request per connection, answered with `reply` and closed.
struct StandIn : QTcpServer {
    struct Request {
        QString path;
        nlohmann::json body;
    };
    std::vector<Request> got;
    QByteArray reply = R"({"id":"0123456789abcdef","issue":"https://github.com/example/issues/1"})";

    StandIn() {
        connect(this, &QTcpServer::newConnection, this, [this] {
            while (QTcpSocket* socket = nextPendingConnection()) {
                auto* buffer = new QByteArray;
                connect(socket, &QTcpSocket::readyRead, socket, [this, socket, buffer] {
                    buffer->append(socket->readAll());
                    const qsizetype end = buffer->indexOf("\r\n\r\n");
                    if (end < 0) return;
                    const QByteArray head = buffer->left(end);
                    qsizetype length = 0;
                    for (const QByteArray& line : head.split('\n'))
                        if (line.toLower().startsWith("content-length:")) length = line.mid(15).trimmed().toLongLong();
                    if (buffer->size() < end + 4 + length) return;
                    const QByteArray body = buffer->mid(end + 4, length);
                    got.push_back({QString::fromLatin1(head.split(' ').value(1)),
                                   nlohmann::json::parse(body.toStdString(), nullptr, false)});
                    socket->write("HTTP/1.1 201 Created\r\nContent-Type: application/json\r\nConnection: close\r\nContent-Length: " +
                                  QByteArray::number(reply.size()) + "\r\n\r\n" + reply);
                    socket->disconnectFromHost();
                    buffer->clear();
                });
                connect(socket, &QTcpSocket::disconnected, socket, [socket, buffer] {
                    delete buffer;
                    socket->deleteLater();
                });
            }
        });
    }
};

bool waitFor(const std::function<bool()>& done, int ms = 8000) {
    QElapsedTimer clock;
    clock.start();
    while (!done() && clock.elapsed() < ms) QApplication::processEvents(QEventLoop::AllEvents, 20);
    return done();
}

} // namespace

void checkFeedback(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines) {
    const QUrl url(feedback::endpoint());
    if (url.isEmpty()) {
        lines << "     feedback: off in this build (TOB_FEEDBACK_URL empty)";
        return;
    }
    // The live Worker: only its health answer (Qt's TLS reaches it; nothing is sent or stored).
    if (url.host() != "127.0.0.1") {
        QNetworkAccessManager network;
        QNetworkReply* reply = network.get(QNetworkRequest(QUrl(feedback::endpoint() + "/v1/health")));
        waitFor([reply] { return reply->isFinished(); }, 20000);
        const QByteArray body = reply->isFinished() ? reply->readAll() : QByteArray();
        check(reply->error() == QNetworkReply::NoError && body.contains("\"ok\":true"),
              "the live feedback Worker answers over HTTPS (" + url.host() + ")");
        if (reply->error() != QNetworkReply::NoError) lines << "     " + reply->errorString();
        reply->deleteLater();
        lines << "     feedback: the dialog and uploads are checked with TOB_FEEDBACK_URL=http://127.0.0.1:47123";
        return;
    }
    StandIn server;
    check(server.listen(QHostAddress::LocalHost, static_cast<quint16>(url.port())), "the feedback stand-in server listens");

    QAction* report = w.findChild<QAction*>("reportBug");
    QAction* share = w.findChild<QAction*>("settingShareBuilds");
    check(report && share, "Help has Report a bug and Settings has Share builds");
    if (!report || !share) return;
    check(feedback::consent() == feedback::Consent::Unasked && !share->isChecked(), "build sharing starts unasked and off");

    // A bug report through the dialog: title, text, the build and a picture of the window.
    report->trigger();
    QDialog* dialog = nullptr;
    waitFor([&] {
        for (QWidget* top : QApplication::topLevelWidgets())
            if (top->objectName() == "reportDialog" && top->isVisible()) dialog = qobject_cast<QDialog*>(top);
        return dialog != nullptr;
    }, 2000);
    check(dialog, "Report a bug opens its window");
    if (!dialog) return;
    auto* title = dialog->findChild<QLineEdit*>("reportTitle");
    auto* text = dialog->findChild<QPlainTextEdit*>("reportText");
    auto* send = dialog->findChild<QPushButton*>("reportSend");
    auto* withBuild = dialog->findChild<QCheckBox*>("reportBuild");
    auto* status = dialog->findChild<QLabel*>("reportStatus");
    check(title && text && send && withBuild && status && !send->isEnabled(), "Send waits for a title and a description");
    if (!title || !text || !send || !withBuild || !status) return;
    title->setText("Window check report");
    text->setPlainText("Sent by the window check");
    check(send->isEnabled() && withBuild->isChecked(), "with both filled in, Send is offered and the build is attached");
    send->click();
    check(waitFor([&] { return status->text().contains("Sent"); }), "the report is sent and its issue linked");
    bool reportOk = false;
    for (const auto& r : server.got)
        if (r.path == "/v1/report" && r.body.is_object())
            reportOk = r.body.value("title", "") == "Window check report" && r.body.contains("build") &&
                       r.body["build"].is_object() && r.body.contains("screenshot") && r.body.value("kind", "") == "bug" &&
                       !r.body.value("installId", "").empty();
    check(reportOk, "the report carries the title, the build, a screenshot and the install id");
    dialog->close();

    // Build sharing: nothing goes while it is off; once on, the build goes with its left-out lines.
    const nlohmann::json build = {{"hero", "Window|Check"}};
    feedback::BuildUpload upload;
    upload.build = &build;
    upload.dps = 1.5e12;
    upload.skill = "Check Skill";
    upload.unsupported = {"+5% Unreadable Line"};
    upload.logNotes = {"Gear: unknown affix 1"};
    const nlohmann::json sheet = nlohmann::json::array({{{"name", "Spell DPS"}, {"id", 10103}, {"values", {2606.69}}}});
    upload.gameSheet = &sheet;
    const std::size_t before = server.got.size();
    feedback::shareBuild(&w, upload);
    waitFor([] { return false; }, 300);
    check(server.got.size() == before, "nothing is uploaded before the player opts in");
    share->trigger();
    check(feedback::consent() == feedback::Consent::Yes, "Settings -> Share builds turns sharing on");
    feedback::shareBuild(&w, upload);
    check(waitFor([&] { return server.got.size() > before; }), "an opted-in build is uploaded");
    if (server.got.size() > before) {
        const auto& body = server.got.back().body;
        check(server.got.back().path == "/v1/builds" && body.is_object() && body.value("skill", "") == "Check Skill" &&
                  body["unsupported"] == nlohmann::json::array({"+5% Unreadable Line"}) &&
                  body["log"]["notes"] == nlohmann::json::array({"Gear: unknown affix 1"}) && body["log"]["sheet"] == sheet,
              "the upload carries the build, its left-out lines, the import's notes and the game's sheet");
    }
    share->trigger();
    check(feedback::consent() == feedback::Consent::No, "and off again");
}
