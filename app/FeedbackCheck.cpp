// The window check's feedback part (TOB_UITEST with TOB_FEEDBACK_URL=http://127.0.0.1:<port>): a stand-in for the
// Worker listens on that port, and the check sends a bug report through Help -> Report a bug and an opted-in build
// upload, then reads what arrived.
#include "FeedbackCheck.h"

#include "BuildLinks.h"
#include "Feedback.h"
#include "LinkHandler.h"
#include "MainWindow.h"
#include "ShareCode.h"

#include <QAction>
#include <QApplication>
#include <QCheckBox>
#include <QClipboard>
#include <QDialog>
#include <QDialogButtonBox>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QNetworkAccessManager>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QPlainTextEdit>
#include <QPushButton>
#include <QTcpServer>
#include <QTcpSocket>
#include <QTimer>
#include <QUrl>

#include <nlohmann/json.hpp>

#include <atomic>
#include <thread>

void checkLinkScheme(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines);

namespace {

// Just enough HTTP for the app's requests: one per connection, answered and closed. `answer` picks the reply by request
// (the feedback Worker's stand-in always answers 201 with `reply`; the build link one answers by path and method).
struct StandIn : QTcpServer {
    struct Request {
        QString method, path;
        nlohmann::json body;
        QByteArray head;
    };
    std::vector<Request> got;
    QByteArray reply = R"({"id":"0123456789abcdef","issue":"https://github.com/example/issues/1"})";
    std::function<std::pair<int, QByteArray>(const Request&)> answer;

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
                    const QList<QByteArray> first = head.split('\n').value(0).split(' ');
                    got.push_back({QString::fromLatin1(first.value(0)), QString::fromLatin1(first.value(1)),
                                   nlohmann::json::parse(body.toStdString(), nullptr, false), head});
                    const auto [status, out] = answer ? answer(got.back()) : std::pair<int, QByteArray>{201, reply};
                    socket->write("HTTP/1.1 " + QByteArray::number(status) + " X\r\nContent-Type: application/json\r\n"
                                  "Connection: close\r\nContent-Length: " + QByteArray::number(out.size()) + "\r\n\r\n" + out);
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

// A modal dialog's top-level window, once it opens (the checks drive dialogs that run their own event loop).
QWidget* openDialog(const QString& name) {
    QWidget* found = nullptr;
    waitFor([&] {
        for (QWidget* top : QApplication::topLevelWidgets())
            if (top->objectName() == name && top->isVisible()) found = top;
        return found != nullptr;
    }, 3000);
    return found;
}

// TLI Companion's short build links (BuildLinks.cpp) against a stand-in for its API (TOB_BUILDLINK_URL=
// http://127.0.0.1:<port>): reading a pasted link's id, Import share code or link with a link, and Share as link
// with its upload and removal. Nothing reaches tlicompanion.com.
void checkBuildLinks(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines) {
    const QUrl url(buildlinks::base());
    if (url.host() != "127.0.0.1") {
        lines << "     build links: " + (url.isEmpty() ? QString("off in this build") : "not checked against " + url.host()) +
                     " (checked with TOB_BUILDLINK_URL=http://127.0.0.1:47124)";
        return;
    }
    check(buildlinks::linkId("Abcd1234") == "Abcd1234" && buildlinks::linkId(" https://tlicompanion.com/b/Abcd1234 ") == "Abcd1234" &&
              buildlinks::linkId("tlicompanion.com/b/Abcd1234.tob1") == "Abcd1234" &&
              buildlinks::linkId("https://tlicompanion.com/b/Abcd1234/?ref=x") == "Abcd1234" &&
              buildlinks::linkId("https://tlicompanion.com/b/Abcd1234#top") == "Abcd1234" && buildlinks::linkId("Abcd123").isEmpty() &&
              buildlinks::linkId("Abcd12345").isEmpty() && buildlinks::linkId("TOB1:AAAADHja").isEmpty() &&
              buildlinks::linkId("https://tlicompanion.com/v#Abcd1234").isEmpty(),
          "a pasted link's id is read as TLI Companion's API page reads it");

    const nlohmann::json build = {{"hero", "Scent Weaver|Sage"}, {"skills", {{"main", "Chain Lightning"}}}, {"character_level", 90}};
    const QByteArray code = sharecode::encode(build).toUtf8();
    StandIn server;
    server.answer = [&](const StandIn::Request& r) -> std::pair<int, QByteArray> {
        if (r.method == "GET" && r.path == "/b/Abcd1234.tob1") return {200, code};
        if (r.method == "POST" && r.path == "/api/public/v1/builds")
            return {201, R"({"id":"Abcd1234","url":"https://tlicompanion.com/b/Abcd1234","deleteKey":"dk-check","created":true})"};
        if (r.method == "DELETE" && r.path == "/api/public/v1/builds/Abcd1234" && r.head.toLower().contains("x-delete-key: dk-check"))
            return {200, R"({"id":"Abcd1234","deleted":true})"};
        return {404, R"({"error":"not found"})"};
    };
    check(server.listen(QHostAddress::LocalHost, static_cast<quint16>(url.port())), "the build link stand-in server listens");
    auto* share = w.findChild<QAction*>("shareLink");
    check(share && share->isVisible(), "Import / Share has Share as link");

    // Import share code or link: a pasted link (any site's: only its id is used) is fetched, then read as a code.
    QTimer::singleShot(0, &w, [&] {
        QWidget* dialog = openDialog("importCodeDialog");
        auto* box = dialog ? dialog->findChild<QPlainTextEdit*>("importCodeText") : nullptr;
        auto* buttons = dialog ? dialog->findChild<QDialogButtonBox*>() : nullptr;
        if (!box || !buttons) return;
        box->setPlainText("https://elsewhere.example/b/Wrong123");   // an unknown id: the dialog stays open and says so
        buttons->button(QDialogButtonBox::Ok)->click();
        auto* status = dialog->findChild<QLabel*>("importCodeStatus");
        check(waitFor([&] { return status->text().contains("no build"); }), "a link to no build is refused with a reason");
        box->setPlainText("https://tlicompanion.com/b/Abcd1234/");
        buttons->button(QDialogButtonBox::Ok)->click();
    });
    const auto imported = buildlinks::importDialog(&w);
    check(imported && *imported == build, "Import share code or link opens the build behind a link");

    // Share as link: the upload carries the code, the suggested title and the name typed; Remove takes it down.
    QTimer::singleShot(0, &w, [&] {
        QWidget* dialog = openDialog("shareLinkDialog");
        auto* title = dialog ? dialog->findChild<QLineEdit*>("shareLinkTitle") : nullptr;
        auto* author = dialog ? dialog->findChild<QLineEdit*>("shareLinkAuthor") : nullptr;
        auto* create = dialog ? dialog->findChild<QPushButton*>("shareLinkCreate") : nullptr;
        auto* link = dialog ? dialog->findChild<QLineEdit*>("shareLinkUrl") : nullptr;
        auto* remove = dialog ? dialog->findChild<QPushButton*>("shareLinkRemove") : nullptr;
        auto* status = dialog ? dialog->findChild<QLabel*>("shareLinkStatus") : nullptr;
        check(title && author && create && link && remove && status && title->text() == "Sage: Chain Lightning",
              "Share as link opens, titled after the hero and main skill");
        if (!title || !author || !create || !link || !remove || !status) return;
        author->setText("Window Check");
        create->click();
        check(waitFor([&] { return link->isVisible(); }) && link->text() == "https://tlicompanion.com/b/Abcd1234" &&
                  QGuiApplication::clipboard()->text() == link->text() && buildlinks::deleteKey("Abcd1234") == "dk-check",
              "Create link shows the link, copies it and keeps its delete key");
        const auto post = std::find_if(server.got.begin(), server.got.end(), [](const StandIn::Request& r) { return r.method == "POST"; });
        check(post != server.got.end() && post->body.is_object() && post->body.value("title", "") == "Sage: Chain Lightning" &&
                  post->body.value("author", "") == "Window Check" &&
                  sharecode::decode(QString::fromStdString(post->body.value("code", ""))) == build && !post->body.contains("installId"),
              "the upload is the build's share code with the title and name, and no install id");
        check(remove->isVisible(), "a link this install made can be removed");
        remove->click();
        const bool removed = waitFor([&] { return status->text().startsWith("Link removed"); });
        check(removed && buildlinks::deleteKey("Abcd1234").isEmpty(), "Remove link takes it down and forgets its delete key");
        if (!removed) lines << "     " + status->text();
        static_cast<QDialog*>(dialog)->accept();
    });
    buildlinks::shareDialog(&w, build);
    checkLinkScheme(w, check, lines);
}

} // namespace

// torchofbuilding:// links (LinkHandler.h): what a link points at, the registry's command (the registry itself is
// never touched with TOB_SETTINGS_DIR set), and links handed to the open window by a second start, as
// linkhandler::beforeWindow does, the id form fetched from the build link stand-in. The window's build is put back.
void checkLinkScheme(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines) {
    using linkhandler::parse;
    const nlohmann::json build = {{"hero", "Scent Weaver|Sage"}, {"skills", {{"main", "Chain Lightning"}}}, {"character_level", 90}};
    const QString code = sharecode::encode(build);
    const auto id = [](const QString& link) { const auto t = parse(link); return t ? t->id : QString("-"); };
    const auto asCode = parse("torchofbuilding://import/" + code);
    check(id("torchofbuilding://import/Abcd1234") == "Abcd1234" && id("TorchOfBuilding://Import/Abcd1234/") == "Abcd1234" &&
              asCode && asCode->code == code && asCode->id.isEmpty() && !parse("torchofbuilding://import/Abcd123") &&
              !parse("torchofbuilding://import/") && !parse("torchofbuilding://delete/Abcd1234") &&
              !parse("https://tlicompanion.com/b/Abcd1234"),
          "a torchofbuilding:// link's build id or share code is read; anything else is refused");
    check(linkhandler::openCommand("C:/Games/TOB/TorchOfBuilding.exe") == R"("C:\Games\TOB\TorchOfBuilding.exe" "%1")",
          "the registered command starts this exe with the link");
    auto* setting = w.findChild<QAction*>("settingLinkScheme");
    check(setting && setting->isCheckable() && setting->isChecked(), "Settings has Open torchofbuilding:// links, on by default");

    auto* mw = static_cast<MainWindow*>(&w);
    const nlohmann::json buildBefore = mw->build_;
    const QString pathBefore = mw->buildPath_;
    const bool dirtyBefore = mw->dirty_;
    QTimer discard;   // a link over unsaved edits asks first: answered Discard
    QObject::connect(&discard, &QTimer::timeout, [] {
        for (QWidget* top : QApplication::topLevelWidgets())
            if (auto* box = qobject_cast<QMessageBox*>(top); box && box->isVisible() && box->windowTitle() == "Unsaved changes")
                box->button(QMessageBox::Discard)->click();
    });
    discard.start(50);
    // A second start hands its link over from its own process; here a thread plays it.
    auto hand = [&](const QString& link) {
        std::atomic<int> sent{-1};
        std::thread second([&] { sent = linkhandler::forward(link) ? 1 : 0; });
        waitFor([&] { return sent >= 0; });
        second.join();
        return sent == 1;
    };
    const int opened = mw->property("linkOpened").toInt();
    const bool handed = hand("torchofbuilding://import/Abcd1234");
    check(handed && waitFor([&] { return mw->property("linkOpened").toInt() == opened + 1; }) &&
              mw->build_.value("character_level", 0) == 90 && mw->buildPath_.isEmpty() && mw->dirty_,
          "a torchofbuilding://import/<id> link handed over by a second start opens the build, unsaved");
    mw->setDirty(true);
    check(hand("torchofbuilding://import/" + code) && waitFor([&] { return mw->property("linkOpened").toInt() == opened + 2; }),
          "a torchofbuilding://import/TOB1:... link opens its code (over unsaved edits, after asking)");
    check(hand("torchofbuilding://import/Wrong123"), "a link to no build is handed over too");
    QWidget* error = openDialog("linkError");
    check(error && mw->property("linkOpened").toInt() == opened + 2, "a link to no build says why and keeps the build");
    if (error) error->close();
    discard.stop();
    if (!handed) lines << "     links: the window's link listener did not answer";
    mw->setBuild(buildBefore);
    mw->buildPath_ = pathBefore;
    mw->setDirty(dirtyBefore);
}

void checkFeedback(QWidget& w, const std::function<void(bool, const QString&)>& check, QStringList& lines) {
    checkBuildLinks(w, check, lines);   // not the feedback Worker, but the same kind of check (a stand-in server)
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
