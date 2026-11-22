#include "DpsAsk.h"

#include <QMetaObject>

#include <string>

QString DpsLine::text() const { return label.arg(dpsPercent(change)); }

QString dpsPercent(double change) { return (change >= 0 ? "+" : "") + QString::number(change * 100.0, 'f', 2) + "%"; }

QString dpsColourName(double change) { return change > 1e-9 ? "#3aa655" : change < -1e-9 ? "#e05555" : ""; }

QString dpsChangeHtml(double change) {
    const QString text = dpsPercent(change), colour = dpsColourName(change);
    return colour.isEmpty() ? text : "<span style='color:" + colour + "'>" + text + "</span>";
}

DpsLines dpsLines(const DpsAsk& ask, const std::vector<double>& dps) {
    DpsLines out;
    if (dps.size() != ask.builds.size() || dps.empty() || !(dps[0] > 0.0)) return out;
    for (int i = 0; i < ask.labels.size(); ++i)
        out.push_back({ask.labels[i], dps[static_cast<std::size_t>(i) + 1] / dps[0] - 1.0});
    return out;
}

std::vector<double> dpsOfAll(const DpsAsk& ask, const std::function<double(const nlohmann::json&)>& dps) {
    std::vector<double> out(ask.builds.size());
    if (out.empty()) return out;
    std::vector<std::future<void>> jobs;
    for (std::size_t i = 1; i < ask.builds.size(); ++i)
        jobs.push_back(std::async(std::launch::async, [&, i] { out[i] = dps(ask.builds[i]); }));
    out[0] = dps(ask.builds[0]);
    for (auto& j : jobs) j.wait();
    return out;
}

QString dpsLinesHtml(const DpsLines& lines) {
    QStringList parts;
    for (const DpsLine& l : lines) parts << l.label.arg(dpsChangeHtml(l.change));
    return parts.join("<br>");
}

QString dpsLinesText(const DpsLines& lines) {
    QStringList parts;
    for (const DpsLine& l : lines) parts << l.text();
    return parts.join("\n");
}

std::optional<DpsLines> DpsAsker::ask(const nlohmann::json& build, const QString& key, const std::function<DpsAsk()>& make) {
    if (!dps_) return DpsLines{};
    const std::size_t hash = std::hash<std::string>{}(build.dump());
    if (hash != build_) {   // the build changed: earlier lines no longer hold
        lines_.clear();
        build_ = hash;
    }
    if (auto it = lines_.find(key); it != lines_.end()) return it->second;
    if (running_) return std::nullopt;   // one at a time: done() asks again for the latest hover
    DpsAsk ask = make();
    if (ask.builds.empty()) return lines_[key] = DpsLines{};
    running_ = true;
    if (job_.valid()) job_.wait();
    job_ = std::async(std::launch::async, [this, dps = dps_, ask = std::move(ask), key, hash] {
        DpsLines lines = dpsLines(ask, dpsOfAll(ask, dps));
        // Back on the asker's thread (dropped if it is gone; its destructor waits for this job first).
        QMetaObject::invokeMethod(this, [this, key, hash, lines = std::move(lines)] {
            running_ = false;
            if (hash == build_) lines_[key] = lines;
            if (done) done();
        }, Qt::QueuedConnection);
    });
    return std::nullopt;
}

void DpsAsker::wait() {
    if (job_.valid()) job_.wait();
}
