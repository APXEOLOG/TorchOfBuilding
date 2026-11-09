#include "GameImages.h"

#include <QDir>
#include <QFile>
#include <QHash>

#include <map>
#include <set>
#include <tuple>

#include <nlohmann/json.hpp>

namespace {

struct Index {
    QString iconDir;
    std::map<std::string, std::vector<std::string>> slates;                // slate slug -> files
    std::map<std::string, std::string> boards;                             // board slug -> file
    std::map<std::pair<std::string, std::string>, std::string> cores;     // (board, name) -> file
    std::map<std::tuple<std::string, int, int>, std::string> nodes;       // (board, col, row) -> file
    std::map<std::string, std::string> pactspirits, fates, prisms;        // name -> file
    std::map<std::string, std::string> gear, gearBases;                   // legendary / base name -> file
    std::map<std::string, std::string> followers, followerSkills;         // letter / Tartarus skill name -> file
    std::map<std::string, std::string> heroes, memories;                  // trait tree slug / memory name -> file
    std::map<std::pair<std::string, std::string>, std::string> heroTraits;   // (trait tree slug, trait) -> file
    std::set<std::string> ultimateRituals;                                // the Ultimate (Aromatic) Blending Rituals
    std::map<std::pair<std::string, int>, std::string> pactNodes;          // (Pactspirit, order) -> file
};

Index& index() {
    static Index k;
    return k;
}

QPixmap load(const std::string& file) {
    static QHash<QString, QPixmap> cache;
    if (file.empty() || index().iconDir.isEmpty()) return {};
    const QString key = QString::fromStdString(file);
    auto it = cache.find(key);
    if (it == cache.end()) {
        // A sharper slate picture cut from an in-game screenshot (tools/art/slates_from_screenshot.py) wins over
        // tlidb's small icon of the same name.
        const QDir dir(index().iconDir);
        QString path = dir.filePath(key);
        if (key.startsWith("slates/")) {
            const QString hd = dir.filePath("slates_hd/" + key.mid(7));
            if (QFile::exists(hd)) path = hd;
        }
        it = cache.insert(key, QPixmap(path));
    }
    return *it;
}

// "Goddess of Hunting's Divinity" -> "Goddess_of_Huntings_Divinity", as tlidb's slugs.
std::string slug(std::string name) {
    std::string out;
    for (char c : name)
        if (c == ' ') out += '_';
        else if (c != '\'') out += c;
    return out;
}

} // namespace

void loadGameImages(const QString& dataDir, const QString& iconDir) {
    Index& k = index();
    k = Index{};
    QFile f(QDir(dataDir).filePath("json/images.json"));
    if (!f.open(QIODevice::ReadOnly)) return;
    const auto j = nlohmann::json::parse(f.readAll().toStdString(), nullptr, false);
    if (!j.is_object()) return;
    k.iconDir = iconDir.isEmpty() ? QDir(dataDir).filePath("icons") : iconDir;
    for (const auto& e : j.value("slates", nlohmann::json::array())) k.slates[e.value("slug", "")].push_back(e.value("image", ""));
    for (const auto& e : j.value("board_icons", nlohmann::json::array())) k.boards[e.value("slug", "")] = e.value("image", "");
    for (const auto& e : j.value("core_talents", nlohmann::json::array()))
        k.cores[{e.value("board", ""), e.value("name", "")}] = e.value("image", "");
    for (const auto& e : j.value("nodes", nlohmann::json::array()))
        k.nodes[{e.value("board", ""), e.value("col", -1), e.value("row", -1)}] = e.value("image", "");
    for (const auto& e : j.value("pactspirits", nlohmann::json::array())) k.pactspirits[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("fates", nlohmann::json::array())) k.fates[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("prisms", nlohmann::json::array())) k.prisms[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("gear", nlohmann::json::array())) k.gear[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("gear_bases", nlohmann::json::array())) k.gearBases[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("followers", nlohmann::json::array())) k.followers[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("follower_skills", nlohmann::json::array()))
        k.followerSkills[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("heroes", nlohmann::json::array())) k.heroes[e.value("slug", "")] = e.value("image", "");
    for (const auto& e : j.value("memories", nlohmann::json::array())) k.memories[e.value("name", "")] = e.value("image", "");
    for (const auto& e : j.value("hero_traits", nlohmann::json::array()))
        k.heroTraits[{e.value("hero", ""), e.value("name", "")}] = e.value("image", "");
    for (const auto& e : j.value("marks", nlohmann::json::array())) {
        if (e.value("name", "") == "Ultimate Blending") {
            for (const auto& r : e.value("rituals", nlohmann::json::array())) k.ultimateRituals.insert(r.get<std::string>());
        }
    }
    for (const auto& e : j.value("pact_nodes", nlohmann::json::array()))
        k.pactNodes[{e.value("pactspirit", ""), e.value("order", 0)}] = e.value("image", "");
}

QPixmap slateImage(const std::string& named, const std::string& god, const std::string& shape, bool flip) {
    const bool isGod = named.empty();
    const auto it = index().slates.find(slug(isGod ? god + "s Divinity" : named));
    if (it == index().slates.end() || it->second.empty()) return {};
    if (!isGod) return load(it->second.front());
    // tlidb's god slate pictures by shape: Z1 is the S, Z2 the flipped S (Z), L2 the L, L1 the flipped L, O1 the
    // 2x2 and T1 the T (matched cell by cell against the pictures).
    const std::string code = shape == "S" ? (flip ? "Z2" : "Z1") : shape == "L" ? (flip ? "L1" : "L2") : shape == "Box" ? "O1"
                             : shape == "T"                     ? "T1"
                                                                : "";
    if (code.empty()) return {};
    for (const std::string& file : it->second)
        if (file.find("_" + code + "_") != std::string::npos) return load(file);
    return {};
}

QPixmap boardImage(const std::string& boardSlug) {
    const auto it = index().boards.find(boardSlug);
    return it == index().boards.end() ? QPixmap() : load(it->second);
}

QPixmap coreTalentImage(const std::string& boardSlug, const std::string& name) {
    const auto it = index().cores.find({boardSlug, name});
    if (it != index().cores.end()) return load(it->second);
    // A core talent from another page (a prism's added core talent): the first page that has it.
    for (const auto& [key, file] : index().cores)
        if (key.second == name) return load(file);
    return {};
}

QPixmap talentImage(const std::string& boardSlug, int col, int row) {
    const auto it = index().nodes.find({boardSlug, col, row});
    return it == index().nodes.end() ? QPixmap() : load(it->second);
}

QPixmap pactspiritImage(const std::string& name) {
    const auto it = index().pactspirits.find(name);
    return it == index().pactspirits.end() ? QPixmap() : load(it->second);
}

QPixmap fateImage(const std::string& name) {
    const auto it = index().fates.find(name);
    return it == index().fates.end() ? QPixmap() : load(it->second);
}

QPixmap prismImage(const std::string& name) {
    const auto it = index().prisms.find(name);
    return it == index().prisms.end() ? QPixmap() : load(it->second);
}

QPixmap pactNodeImage(const std::string& pactspirit, int order) {
    const auto it = index().pactNodes.find({pactspirit, order});
    return it == index().pactNodes.end() ? QPixmap() : load(it->second);
}

QPixmap gearImage(const std::string& name) {
    const Index& k = index();
    if (const auto it = k.gear.find(name); it != k.gear.end()) return load(it->second);
    if (const auto it = k.gearBases.find(name); it != k.gearBases.end()) return load(it->second);
    return {};
}

QPixmap followerImage(const std::string& type) {
    const auto it = index().followers.find("Recommendation Letter - " + type);
    return it == index().followers.end() ? QPixmap() : load(it->second);
}

QPixmap followerSkillImage(const std::string& name) {
    const auto it = index().followerSkills.find(name);
    return it == index().followerSkills.end() ? QPixmap() : load(it->second);
}

QPixmap heroImage(const std::string& treeSlug) {
    const auto it = index().heroes.find(treeSlug);
    return it == index().heroes.end() ? QPixmap() : load(it->second);
}

QPixmap heroTraitImage(const std::string& treeSlug, const std::string& name) {
    const auto it = index().heroTraits.find({treeSlug, name});
    return it == index().heroTraits.end() ? QPixmap() : load(it->second);
}

QPixmap memoryImage(const std::string& name) {
    const auto it = index().memories.find(name);
    return it == index().memories.end() ? QPixmap() : load(it->second);
}

QPixmap ingredientImage(const std::string& name) { return load("ingredients/" + name + ".png"); }

QPixmap netherKingCellLoop() { return load("slates_hd/netherking_cell_loop.jpg"); }

QPixmap SlateLoop::frame(int k) const {
    if (jpegs_.empty()) return {};
    k = ((k % frames()) + frames()) % frames();
    for (const auto& [at, pic] : recent_)
        if (at == k) return pic;
    QPixmap pic;
    pic.loadFromData(jpegs_[std::size_t(k)], "JPG");
    recent_.insert(recent_.begin(), {k, pic});
    if (recent_.size() > 4) recent_.pop_back();   // the shown frame, the next, and a little slack
    return pic;
}

const SlateLoop& slateLoop(const std::string& look) {
    static std::map<std::string, SlateLoop> cache;
    static nlohmann::json manifest;
    static bool read = false;
    if (const auto it = cache.find(look); it != cache.end()) return it->second;
    const QDir dir(index().iconDir);
    if (!read) {
        read = true;
        QFile file(dir.filePath("slates_hd/slate_loops.json"));
        if (!index().iconDir.isEmpty() && file.open(QIODevice::ReadOnly))
            manifest = nlohmann::json::parse(file.readAll().toStdString(), nullptr, false);
    }
    SlateLoop loop;
    if (manifest.is_object() && manifest.contains(look) && manifest[look].is_object()) {
        const nlohmann::json& m = manifest[look];
        loop.seconds = std::max(0.1, m.value("seconds", 1.0));
        loop.extent = std::max(1, m.value("extent", 3));
        loop.cover = m.value("fit", std::string("centred")) == "cover";
        // "TOBLOOP1", the frame count, then each frame: its byte count and its JPEG.
        QFile file(dir.filePath(QString::fromStdString("slates_hd/" + m.value("file", std::string()))));
        if (file.open(QIODevice::ReadOnly)) {
            const QByteArray all = file.readAll();
            auto u32 = [&](qsizetype at) {
                return at + 4 <= all.size() ? quint32(uchar(all[at])) | quint32(uchar(all[at + 1])) << 8 |
                                                  quint32(uchar(all[at + 2])) << 16 | quint32(uchar(all[at + 3])) << 24
                                            : 0u;
            };
            if (all.startsWith("TOBLOOP1")) {
                const quint32 count = u32(8);
                qsizetype at = 12;
                for (quint32 k = 0; k < count && at + 4 <= all.size(); ++k) {
                    const quint32 size = u32(at);
                    if (at + 4 + qsizetype(size) > all.size()) break;
                    loop.jpegs_.push_back(all.mid(at + 4, size));
                    at += 4 + size;
                }
            }
        }
    }
    return cache.emplace(look, std::move(loop)).first->second;
}

QPixmap godPortrait(const std::string& godSlug) { return load("talent_art/portrait_" + godSlug + ".png"); }

const TalentArt& talentArt(const std::string& godSlug) {
    static std::map<std::string, TalentArt> cache;
    auto it = cache.find(godSlug);
    if (it != cache.end()) return it->second;
    TalentArt art;
    art.picture = load("talent_art/" + godSlug + ".jpg");
    QFile file(QDir(index().iconDir).filePath(QString::fromStdString("talent_art/" + godSlug + ".json")));
    if (!art.picture.isNull() && file.open(QIODevice::ReadOnly)) {
        const nlohmann::json grid = nlohmann::json::parse(file.readAll().toStdString(), nullptr, false);
        if (grid.is_object()) {
            art.x0 = grid.value("x0", 0.0);
            art.y0 = grid.value("y0", 0.0);
            art.dx = grid.value("dx", 1.0);
            art.dy = grid.value("dy", 1.0);
            art.r = grid.value("r", 1.0);
        }
    } else {
        art.picture = QPixmap();
    }
    return cache.emplace(godSlug, art).first->second;
}

bool isUltimateRitual(const std::string& ritual) { return index().ultimateRituals.contains(ritual); }
