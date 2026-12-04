#include "GameLog.h"

#include "HeroEditor.h"
#include "PrismDialog.h"
#include "SlateEditor.h"
#include "TalentEditor.h"

#include "CraftDialog.h"
#include "Editors.h"
#include "tob/Build.h"

#include <algorithm>
#include <limits>
#include <optional>
#include <tuple>
#include <cctype>
#include <cmath>
#include <cstdlib>
#include <map>
#include <regex>
#include <set>
#include <sstream>

namespace gamelog {

const Node* Node::get(const std::string& k) const {
    for (const Node& n : kids)
        if (n.key == k) return &n;
    return nullptr;
}

std::string Node::val(const std::string& k) const {
    const Node* n = get(k);
    return n ? n->value : std::string();
}

namespace {

std::string trim(const std::string& s) {
    const auto a = s.find_first_not_of(' ');
    if (a == std::string::npos) return {};
    return s.substr(a, s.find_last_not_of(' ') - a + 1);
}

// A dump line: its first non-space character is '|' or '+', and it names at least one key.
bool isTreeLine(const std::string& line) {
    const auto a = line.find_first_not_of(' ');
    return a != std::string::npos && (line[a] == '|' || line[a] == '+') && line.find('+') != std::string::npos;
}

}  // namespace

// "|   |    +Prefix+1+Id [107320000]": each "+key" starts at a column; a key's parent is the nearest key before it at
// a smaller column (an earlier line's, or the previous key on the same line). Continuation lines repeat the parents'
// columns as '|'.
std::vector<Node> parseDumps(const std::string& text) {
    std::vector<Node> dumps;
    std::vector<std::pair<std::size_t, Node*>> stack;   // (column, node); pointers stay valid, see below
    std::string line;
    bool inDump = false;
    // Line by line without a copy of the text, which can be 256 MB (the alpha tester's 3 GB log, 2026-10-28).
    for (std::size_t at = 0; at < text.size();) {
        std::size_t lineEnd = text.find('\n', at);
        if (lineEnd == std::string::npos) lineEnd = text.size();
        line.assign(text, at, lineEnd - at);
        at = lineEnd + 1;
        if (!line.empty() && line.back() == '\r') line.pop_back();
        if (!isTreeLine(line)) {
            inDump = false;
            continue;
        }
        if (!inDump) {
            dumps.emplace_back();
            stack.assign(1, {0, &dumps.back()});
            stack[0].first = static_cast<std::size_t>(-1);   // the root sits left of every column
            inDump = true;
        }
        std::string value;
        std::string body = line;
        if (!line.empty() && line.back() == ']')
            if (const auto open = line.rfind('['); open != std::string::npos) {
                value = line.substr(open + 1, line.size() - open - 2);
                body = line.substr(0, open);
            }
        std::vector<std::size_t> pluses;
        for (std::size_t i = 0; i < body.size(); ++i)
            if (body[i] == '+') pluses.push_back(i);
        if (pluses.empty()) continue;
        // Only the top of the stack gains children, and a node's own position (in its parent's list) does not
        // move while it is on the stack, so the stored pointers stay valid.
        while (stack.size() > 1 && stack.back().first >= pluses.front()) stack.pop_back();
        Node* parent = stack.back().second;
        for (std::size_t i = 0; i < pluses.size(); ++i) {
            const std::size_t end = i + 1 < pluses.size() ? pluses[i + 1] : body.size();
            Node child;
            child.key = trim(body.substr(pluses[i] + 1, end - pluses[i] - 1));
            parent->kids.push_back(std::move(child));
            parent = &parent->kids.back();
            stack.push_back({pluses[i], parent});
        }
        parent->value = value;
    }
    return dumps;
}

namespace {

// The game's worn-item slot numbers (page -1), read from the owner's character on 2026-10-26: each slot's item
// type is unambiguous there (a wand pair, one helmet, two rings, ...).
const std::map<int, std::string> kSlots = {
    {1, "Helmet"}, {2, "Main Hand"}, {3, "Off Hand"}, {4, "Chest"}, {5, "Amulet"},
    {6, "Ring 1"}, {7, "Ring 2"}, {8, "Belt"}, {9, "Gloves"}, {10, "Boots"},
};

long long toId(const std::string& s) {
    try {
        return s.empty() ? 0 : std::stoll(s);
    } catch (...) {
        return 0;
    }
}

std::vector<Affix> affixes(const Node& item, const std::string& key) {
    std::vector<Affix> out;
    const Node* list = item.get(key);
    if (!list) return out;
    for (const Node& entry : list->kids) {
        Affix a;
        a.id = toId(entry.val("Id"));
        if (const Node* dyn = entry.get("DynArgs"))
            for (const Node& d : dyn->kids) {
                try {
                    a.values.push_back(std::stod(d.value));
                } catch (...) {
                }
            }
        if (a.id) out.push_back(std::move(a));
    }
    return out;
}

void collect(const Node& n, std::map<int, Item>& worn) {
    if (n.val("PageId") == "-1")
        if (const Node* item = n.get("Item"); item && n.get("Index")) {
            Item it;
            it.gameSlot = static_cast<int>(toId(n.val("Index")));
            if (auto s = kSlots.find(it.gameSlot); s != kSlots.end()) it.slot = s->second;
            it.base = toId(item->val("BaseId"));
            it.legendary = toId(item->val("UniqueItmId"));
            it.level = static_cast<int>(toId(item->val("Level")));
            it.corroded = item->val("Corrode") == "true";
            it.energy = static_cast<int>(toId(item->val("cost")));
            it.prefixes = affixes(*item, "Prefix");
            it.suffixes = affixes(*item, "Suffix");
            it.baseAffixes = affixes(*item, "BaseAffix");
            it.tower = affixes(*item, "ChipAffix");
            it.blending = affixes(*item, "EnchantAffixs");
            worn[it.gameSlot] = std::move(it);   // a later login replaces an earlier one
        }
    for (const Node& k : n.kids) collect(k, worn);
}

}  // namespace

std::size_t lastCharacterStart(const std::string& text) {
    static const std::string kKey = "+PlayerId [";
    std::vector<std::pair<std::size_t, std::string>> records;
    for (std::size_t at = text.find(kKey); at != std::string::npos; at = text.find(kKey, at + kKey.size())) {
        const std::size_t from = at + kKey.size(), close = text.find(']', from);
        if (close == std::string::npos) break;
        records.push_back({at, text.substr(from, close - from)});
    }
    if (records.empty()) return 0;
    std::size_t lastOther = std::string::npos;
    for (const auto& [at, id] : records)
        if (id != records.back().second) lastOther = at;
    if (lastOther == std::string::npos) return 0;
    const std::size_t login = text.find("GetPlayerData", lastOther);
    if (login == std::string::npos) return 0;
    const std::size_t line = text.rfind('\n', login);
    return line == std::string::npos ? 0 : line + 1;
}

std::vector<Item> wornItems(const std::string& text) {
    std::map<int, Item> worn;
    for (const Node& dump : parseDumps(text)) collect(dump, worn);
    std::vector<Item> out;
    for (auto& [_, it] : worn) out.push_back(std::move(it));
    return out;
}

namespace {

// For comparing tlidb's page text with our data: lower case, no spaces or '|' (the id table joins a two-part line
// with a space, our data with " | "), one kind of dash.
std::string norm(const std::string& s) {
    std::string out;
    for (std::size_t i = 0; i < s.size(); ++i) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c == 0xE2 && i + 2 < s.size() && static_cast<unsigned char>(s[i + 1]) == 0x80 &&
            (static_cast<unsigned char>(s[i + 2]) == 0x93 || static_cast<unsigned char>(s[i + 2]) == 0x94)) {
            out += '-';
            i += 2;
        } else if (!std::isspace(c) && c != '|') {
            out += static_cast<char>(std::tolower(c));
        }
    }
    return out;
}

// The "(a–b)" ranges of a line, in order.
std::vector<std::pair<double, double>> ranges(const std::string& text) {
    static const std::regex kRange(R"(\((-?[0-9.]+)\s*(?:\xE2\x80\x93|-)\s*(-?[0-9.]+)\))");
    std::vector<std::pair<double, double>> out;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), kRange); it != std::sregex_iterator(); ++it) {
        const double a = std::stod((*it)[1].str()), b = std::stod((*it)[2].str());
        out.push_back({std::min(a, b), std::max(a, b)});
    }
    return out;
}

bool within(double v, const std::pair<double, double>& r) { return v >= r.first - 1e-9 && v <= r.second + 1e-9; }

// The log's rolls placed on a line's ranges. The log keeps one roll per distinct value, so a line that repeats a
// range ("+(37–47)% Cast Speed | +(37–47)% Minion Cast Speed") reuses it; a roll outside its range is still taken
// in order, and a range with no roll left gets its top (as the crafter and Skills tab start a roll).
// Ranges given their top because the log had no roll for them, counted per item by importGear.
int toppedRanges = 0;

std::vector<double> fit(const std::vector<double>& rolls, const std::string& text) {
    std::vector<double> out;
    const auto rs = ranges(text);
    for (std::size_t i = 0; i < rs.size(); ++i) {
        if (i < rolls.size() && within(rolls[i], rs[i])) {
            out.push_back(rolls[i]);
            continue;
        }
        auto in = std::find_if(rolls.begin(), rolls.end(), [&](double v) { return within(v, rs[i]); });
        if (in == rolls.end() && i >= rolls.size()) ++toppedRanges;
        out.push_back(in != rolls.end() ? *in : i < rolls.size() ? rolls[i] : rs[i].second);
    }
    return out;
}

bool fits(const std::vector<double>& rolls, const std::string& text) {
    const auto rs = ranges(text);
    const int topped = toppedRanges;
    const auto v = fit(rolls, text);
    toppedRanges = topped;
    for (std::size_t i = 0; i < rs.size(); ++i)
        if (!within(v[i], rs[i])) return false;
    return true;
}

std::string idText(const nlohmann::json& table, long long id) {
    const std::string key = std::to_string(id);
    return table.contains(key) ? table[key].get<std::string>() : std::string();
}

// A crafted or Vorax affix: family = id / 100, tier = id % 100 ("0", "1", ...; 80 is "0+", the corroded T0, read from
// the owner's items on 2026-10-28: their rolls sit in tlidb's 0+ ranges). The tier whose ranges hold the rolls is
// taken, the id's own tier first; with none, the tier nearest the first roll (tlidb lacks some low tiers, e.g. a
// ring's T7 Critical Strike Rating), and `note` says so.
bool affixRow(const nlohmann::json& rows, const Affix& a, nlohmann::json& out, std::string& note) {
    const long long family = a.id / 100;
    const std::string tier = a.id % 100 == 80 ? "0+" : std::to_string(a.id % 100);
    const nlohmann::json* pick = nullptr;
    for (const auto& r : rows) {
        if (r.value("family", 0LL) != family) continue;
        const bool rollsFit = fits(a.values, r.value("text", ""));
        if (rollsFit && r.value("tier", "") == tier) {
            pick = &r;
            break;
        }
        if (rollsFit && !pick) pick = &r;
    }
    if (!pick)
        for (const auto& r : rows)
            if (r.value("family", 0LL) == family && r.value("tier", "") == tier) pick = &r;
    if (!pick && !a.values.empty()) {
        double best = std::numeric_limits<double>::max();
        for (const auto& r : rows) {
            if (r.value("family", 0LL) != family) continue;
            const auto rs = ranges(r.value("text", ""));
            if (rs.empty()) continue;
            const double gap = std::max({0.0, rs[0].first - a.values[0], a.values[0] - rs[0].second});
            if (gap < best) best = gap, pick = &r;
        }
        if (pick) note = "affix " + std::to_string(a.id) + ": tier " + tier + " isn't in tlidb's table, so the roll was put on T" +
                         pick->value("tier", "") + " (" + pick->value("text", "") + ")";
    }
    if (!pick) return false;
    out = {{"family", family}, {"tier", pick->value("tier", "")}, {"upgrade", 0}, {"values", fit(a.values, pick->value("text", ""))}};
    return true;
}

// `text` matched against a list of lines (strings, or objects with "text"); the list's own spelling is returned.
std::string findLine(const nlohmann::json& list, const std::string& text) {
    if (text.empty() || !list.is_array()) return {};
    const std::string want = norm(text);
    for (const auto& e : list) {
        const std::string t = e.is_string() ? e.get<std::string>() : e.value("text", "");
        if (norm(t) == want) return t;
    }
    return {};
}

// A Blending line: the id table names some blends only ("Divine Grace" for "[Divine Grace] Changes the base effect of
// all Blessings to: ..."), so a bare name matches the line it heads.
std::string findBlend(const nlohmann::json& list, const std::string& text) {
    if (std::string line = findLine(list, text); !line.empty() || text.empty() || !list.is_array()) return line;
    const std::string head = norm("[" + text + "]");
    for (const auto& e : list) {
        const std::string t = e.is_string() ? e.get<std::string>() : e.value("text", "");
        if (norm(t).starts_with(head)) return t;
    }
    return {};
}

const nlohmann::json* legendaryNamed(const nlohmann::json& legendaries, const std::string& name) {
    if (legendaries.contains(name)) return &legendaries[name];
    for (const auto& [_, l] : legendaries.items())
        if (l.value("name", "") == name) return &l;
    return nullptr;
}

// The legendary whose fixed line has this id (legendaries.json "lines"[].id), and the line's index.
const nlohmann::json* legendaryWithLine(const nlohmann::json& legendaries, long long lineId, std::size_t& index) {
    for (const auto& [_, l] : legendaries.items()) {
        const auto& lines = l.value("lines", nlohmann::json::array());
        for (std::size_t i = 0; i < lines.size(); ++i)
            if (lines[i].value("id", 0LL) == lineId) {
                index = i;
                return &l;
            }
        const nlohmann::json pairs = l.value("pair_ids", nlohmann::json::object());   // named: items() of a temporary dangles
        for (const auto& [group, options] : pairs.items())
            for (const auto& option : options)
                for (const auto& id : option)
                    if (id.get<long long>() == lineId) return &l;
    }
    return nullptr;
}

// A legendary that rolls one of a few line pairs (Unholy Prayer's Blessings; legendaries.json pair_ids) or of a few lines
// (Oathkeeper's element): this affix's pair becomes the group's choice, once for both its lines, with a lone line's rolls.
bool pickedPair(const nlohmann::json& leg, const Affix& affix, bool corroded, nlohmann::json& choices) {
    const nlohmann::json pairs = leg.value("pair_ids", nlohmann::json::object());
    for (const auto& [group, options] : pairs.items())
        for (std::size_t i = 0; i < options.size(); ++i)
            for (const auto& id : options[i]) {
                if (id.get<long long>() != affix.id / 10) continue;
                for (auto& c : choices)
                    if (c.value("group", "") == group) {
                        c["corroded"] = c.value("corroded", false) || corroded;
                        return true;
                    }
                nlohmann::json values = nlohmann::json::array();
                if (options[i].size() == 1) {
                    const nlohmann::json texts = leg.value("variants", nlohmann::json::object())
                                                     .value(corroded ? group + " Corroded" : group, nlohmann::json::array());
                    if (i < texts.size()) values = fit(affix.values, texts[i].get<std::string>());
                }
                choices.push_back({{"group", group}, {"index", static_cast<int>(i)}, {"corroded", corroded}, {"values", values}});
                return true;
            }
    return false;
}

std::string slotNote(const Item& it) { return it.slot.empty() ? "game slot " + std::to_string(it.gameSlot) : it.slot; }

Imported legendaryItem(const Item& it, const CraftData& data, const nlohmann::json& ids) {
    Imported out{it.slot, nullptr, {}};
    const std::string key = std::to_string(it.legendary);
    const nlohmann::json* known =
        ids.contains("legendaries") && ids["legendaries"].contains(key) ? &ids["legendaries"][key] : nullptr;
    const nlohmann::json* leg = known ? legendaryNamed(data.legendaries, known->value("name", "")) : nullptr;
    // Not in item_ids.json: its fixed lines' ids name it too.
    std::size_t unused = 0;
    for (const auto* list : {&it.prefixes, &it.suffixes})
        for (const Affix& a : *list)
            if (!leg) leg = legendaryWithLine(data.legendaries, a.id / 10, unused);
    if (!leg) {
        out.notes.push_back(slotNote(it) + ": unknown legendary (game id " + key + ")");
        return out;
    }
    const auto& defs = leg->value("lines", nlohmann::json::array());
    nlohmann::json lines = nlohmann::json::array();
    for (const auto& d : defs) lines.push_back({{"corroded", false}, {"values", fit({}, d.value("text", ""))}});
    toppedRanges = 0;  // the defaults above, replaced by the log's lines below
    nlohmann::json choices = nlohmann::json::array();
    int corrodedLines = 0;
    for (const auto* list : {&it.prefixes, &it.suffixes})
        for (const Affix& a : *list) {
            const bool corroded = a.id % 10 == 0;
            // The id's last digit is the line's tier: 0 corroded, 1 normal, 2 and 3 the lower ones lower-level
            // legendaries roll (legendary_tiers.json; a tier it lacks reads as the normal line).
            const int tier = static_cast<int>(a.id % 10);
            bool placed = false;
            for (std::size_t i = 0; i < defs.size(); ++i)
                if (defs[i].value("id", 0LL) == a.id / 10) {
                    const int lowerTiers = static_cast<int>(defs[i].value("lower", nlohmann::json::array()).size());
                    const int known = tier >= 2 && tier - 1 <= lowerTiers ? tier : corroded ? 0 : 1;
                    lines[i] = {{"corroded", corroded}, {"values", fit(a.values, legendaryLineText(defs[i], known))}};
                    if (known >= 2) lines[i]["tier"] = known;
                    placed = true;
                }
            if (!placed) placed = pickedPair(*leg, a, corroded, choices);
            // A random line ("<You have a random Lv. 20 Precise Bonus Damage Aura>"): found by its text in the
            // legendary's choice groups; "... Corroded" groups hold the corroded texts.
            const std::string text = known && known->contains("lines") ? idText((*known)["lines"], a.id) : std::string();
            const nlohmann::json variants = leg->value("variants", nlohmann::json::object());
            // The groups in the card's order (random_order: Pantheon's Elegy's Six Gods Dirge comes before its Six Gods
            // and Lesser Deities ones, which sort first by name), each with its Corroded list after it.
            const nlohmann::json order = leg->value("random_order", nlohmann::json::array());
            std::vector<std::string> groups;
            for (const auto& g : order)
                if (g.is_string() && std::find(groups.begin(), groups.end(), g.get<std::string>()) == groups.end()) {
                    groups.push_back(g.get<std::string>());
                    groups.push_back(g.get<std::string>() + " Corroded");
                }
            for (const auto& [group, options] : variants.items())
                if (std::find(groups.begin(), groups.end(), group) == groups.end()) groups.push_back(group);
            if (!placed && !text.empty())
                for (const std::string& group : groups) {
                    if (group.empty() || group[0] != '<' || !variants.contains(group)) continue;
                    const nlohmann::json& options = variants[group];
                    const std::string found = findLine(options, text);
                    if (found.empty()) continue;
                    const bool corrodedGroup = group.size() > 9 && group.ends_with(" Corroded");
                    const std::string base = corrodedGroup ? group.substr(0, group.size() - 9) : group;
                    // A group fills as many lines as the item rolls of it (Pantheon's Elegy: one Six Gods Dirge, then
                    // two that may be Lesser Deities'), so a God's Dirge after the first goes to the next group.
                    const int rolled = static_cast<int>(std::count_if(choices.begin(), choices.end(), [&](const nlohmann::json& c) {
                        return c.value("group", "") == base;
                    }));
                    const long long rolls = order.empty() ? 1 : std::count(order.begin(), order.end(), nlohmann::json(base));
                    if (rolled >= std::max(1LL, rolls)) continue;
                    int index = static_cast<int>(
                        std::find(options.begin(), options.end(), nlohmann::json(found)) - options.begin());
                    // A Corroded list twice the group's length pairs each option with its corroded line.
                    if (corrodedGroup && options.size() == 2 * variants.value(base, nlohmann::json::array()).size()) index /= 2;
                    choices.push_back({{"group", base}, {"index", index}, {"corroded", corrodedGroup}, {"values", fit(a.values, found)}});
                    placed = true;
                    break;
                }
            if (!placed) out.notes.push_back(slotNote(it) + ": " + leg->value("name", "") + " affix " + std::to_string(a.id) +
                                             (text.empty() ? "" : " (" + text + ")") + " left out");
            else if (corroded) ++corrodedLines;
        }
    nlohmann::json legendary = {{"name", leg->value("name", "")}, {"lines", lines}};
    if (!choices.empty()) legendary["choices"] = choices;
    std::string corrosion = "none";
    nlohmann::json bases = nlohmann::json::array();
    for (const Affix& a : it.baseAffixes) {
        const std::string text = idText(ids["affixes"], a.id);
        if (text.empty()) {
            out.notes.push_back(slotNote(it) + ": unknown base affix " + std::to_string(a.id) + " left out");
            continue;
        }
        // A legendary's only base line is its corrosion mutation ("Has Hasten"), one of its gear type's Corrosion
        // Base lines.
        std::string line;
        for (const auto& [_, type] : data.gearTypes.items())
            if (line.empty()) line = findLine(type.value("corrosion_base", nlohmann::json::array()), text);
        if (line.empty()) {
            out.notes.push_back(slotNote(it) + ": mutation " + std::to_string(a.id) + " (" + text + ") left out");
            continue;
        }
        corrosion = "mutation";
        legendary["mutation"] = {{"text", line}, {"values", fit(a.values, line)}};
        bases.push_back(legendary["mutation"]);
    }
    // Made from First Aember (tlidb): a Matchless Legendary Glove with Aember Bases (up to 4) and 3 lines upgraded by a
    // corroded First Aember's Desecration. Two or more bases, three corroded lines, or bases with corroded lines can only
    // come from it; one base alone reads as an ordinary Mutation.
    const std::string gloveSlug = leg->value("slug", "");
    bool matchless = false;
    for (const auto& [name, type] : data.gearTypes.items())
        for (const auto& slug : type.value("matchless", nlohmann::json::array()))
            matchless = matchless || (name.ends_with("Gloves") && slug == gloveSlug && gloveSlug != "First_Aember");
    if (matchless && (bases.size() >= 2 || corrodedLines == 3 || (!bases.empty() && corrodedLines > 0))) {
        corrosion = "aember";
        legendary.erase("mutation");
        legendary["aember"] = bases;
    } else if (bases.size() > 1) {
        out.notes.push_back(slotNote(it) + ": " + std::to_string(bases.size()) + " Corrosion Bases; only the last is kept");
    }
    if (corrosion == "none" && corrodedLines > 0) {
        // Arrogance corrodes one line and Desecration two (owner); no outcome corrodes more.
        corrosion = corrodedLines == 1 ? "arrogance" : corrodedLines == 2 ? "desecration" : "void";
        if (corrodedLines > 2)
            out.notes.push_back(slotNote(it) + ": " + std::to_string(corrodedLines) +
                                " corroded affixes, more than any corrosion gives; the editor keeps none of them corroded");
    } else if (corrosion == "none" && it.corroded) {
        corrosion = "void";
    }
    nlohmann::json blending;
    // Legendary belts take blends; legendary weapons cannot be sequenced (owner), so a TOWER line here is unexpected.
    for (const auto& [list, what] : {std::pair{&it.tower, "TOWER Sequence"}, std::pair{&it.blending, "Blending"}})
        for (const Affix& a : *list) {
            const std::string text = idText(ids["affixes"], a.id);
            const std::string line = list == &it.blending ? findBlend(data.crafting.value("blending", nlohmann::json::array()), text) : "";
            if (!line.empty()) {
                blending = {{"text", line}, {"values", fit(a.values, line)}};
                continue;
            }
            out.notes.push_back(slotNote(it) + ": " + what + " " + std::to_string(a.id) + (text.empty() ? "" : " (" + text + ")") +
                                (list == &it.tower ? " left out (legendary weapons can't be sequenced)" : " left out (not in tlidb's Blending Rituals)"));
        }
    out.craft = {{"kind", "legendary"}, {"corrosion", corrosion}, {"legendary", legendary}};
    if (!blending.is_null()) out.craft["blending"] = blending;
    return out;
}

Imported craftedItem(const Item& it, const nlohmann::json& base, const CraftData& data, const nlohmann::json& ids) {
    Imported out{it.slot, nullptr, {}};
    const bool vorax = base.value("vorax", false);
    const std::string type = base.value("type", "");
    const nlohmann::json& pool = vorax ? data.vorax : data.gearTypes;
    if (!pool.contains(type)) {
        out.notes.push_back(slotNote(it) + ": gear type " + type + " not in our data");
        return out;
    }
    const nlohmann::json& typeData = pool[type];
    nlohmann::json craft = {{"kind", vorax ? "vorax" : "crafted"}, {"type", type}, {"ilvl", it.level}, {"corrosion", "none"},
                            {"base_affixes", nlohmann::json::array()}, {"prefixes", nlohmann::json::array()},
                            {"suffixes", nlohmann::json::array()}};
    if (!vorax) craft["base"] = base.value("name", "");
    nlohmann::json organ;
    for (auto [list, key] : {std::pair{&it.prefixes, "prefixes"}, std::pair{&it.suffixes, "suffixes"}})
        for (const Affix& a : *list) {
            nlohmann::json row;
            std::string note;
            if (affixRow(typeData.value(key, nlohmann::json::array()), a, row, note)) {
                craft[key].push_back(row);
                if (!note.empty()) out.notes.push_back(slotNote(it) + ": " + note);
                continue;
            }
            // A Vorax limb's grafted organ: a legendary's fixed line ("Absolve My Sin" of Silent Avowal).
            std::size_t index = 0;
            if (const nlohmann::json* leg = vorax ? legendaryWithLine(data.legendaries, a.id / 10, index) : nullptr) {
                const bool corroded = a.id % 10 == 0;
                const auto& def = (*leg)["lines"][index];
                if (organ.is_null()) organ = {{"legendary", leg->value("name", "")}, {"lines", nlohmann::json::array()}};
                // The slot it rolled on: its side and place in that list, as the game's card shows it (owner).
                organ["lines"].push_back({{"text", def.value("text", "")}, {"corroded", corroded},
                                          {"values", fit(a.values, def.value(corroded ? "corroded" : "text", ""))},
                                          {"side", std::string(key) == "prefixes" ? "prefix" : "suffix"},
                                          {"at", static_cast<int>(&a - list->data())}});
                continue;
            }
            const std::string text = idText(ids["affixes"], a.id);
            out.notes.push_back(slotNote(it) + ": affix " + std::to_string(a.id) + (text.empty() ? "" : " (" + text + ")") +
                                " left out");
        }
    if (!organ.is_null()) craft["organ"] = organ;
    for (const Affix& a : it.baseAffixes) {
        const std::string text = idText(ids["affixes"], a.id);
        std::string line = findLine(typeData.value("base_affixes", nlohmann::json::array()), text);
        if (line.empty()) {
            // A corrosion base replaces the base affixes (Mutation).
            line = findLine(typeData.value("corrosion_base", nlohmann::json::array()), text);
            if (!line.empty()) craft["corrosion"] = "mutation";
        }
        if (line.empty()) {
            out.notes.push_back(slotNote(it) + ": base affix " + std::to_string(a.id) + (text.empty() ? "" : " (" + text + ")") +
                                " left out");
            continue;
        }
        craft["base_affixes"].push_back({{"text", line}, {"values", fit(a.values, line)}});
    }
    auto extra = [&](const std::vector<Affix>& list, const nlohmann::json& options, const char* key, const char* what) {
        for (const Affix& a : list) {
            std::string text = idText(ids["affixes"], a.id);
            // A TOWER line's last three digits name its gear group (009 bows, 032 wands, 080-082 shields), and tlidb's id
            // table has each line under one group only; the text is the same for every group.
            const std::string prefix = std::to_string(a.id / 1000);
            if (text.empty() && key == std::string("tower"))
                for (const auto& [id, t] : ids["affixes"].items())
                    if (id.size() == prefix.size() + 3 && id.starts_with(prefix)) {
                        text = t.get<std::string>();
                        break;
                    }
            const std::string line = key == std::string("blending") ? findBlend(options, text) : findLine(options, text);
            if (line.empty()) {
                out.notes.push_back(slotNote(it) + ": " + what + " " + std::to_string(a.id) + (text.empty() ? "" : " (" + text + ")") +
                                    " left out");
                continue;
            }
            craft[key] = {{"text", line}, {"values", fit(a.values, line)}};
        }
    };
    extra(it.tower, data.crafting.value("tower_sequence", nlohmann::json::array()), "tower", "TOWER Sequence affix");
    extra(it.blending, data.crafting.value("blending", nlohmann::json::array()), "blending", "Blending affix");
    // Any other corrosion's effect already shows in the tiers and values read above, so the item is marked corroded
    // only: Void for crafted gear, Festered for a Vorax limb. A corroded organ line needs a limb outcome that picks
    // random lines: Hyperplastic for one, Limb-Stitched for two (owner).
    int corrodedOrgans = 0;
    for (const auto& l : organ.is_null() ? nlohmann::json::array() : organ["lines"]) corrodedOrgans += l.value("corroded", false);
    if (it.corroded && craft["corrosion"] == "none")
        craft["corrosion"] = !vorax ? "void" : corrodedOrgans == 1 ? "hyperplastic" : corrodedOrgans == 2 ? "stitched" : "festered";
    out.craft = craft;
    return out;
}

}  // namespace

std::vector<Imported> importGear(const std::vector<Item>& items, const CraftData& data, const nlohmann::json& itemIds) {
    std::vector<Imported> out;
    // Every table present, so lookups below never index a missing key.
    nlohmann::json ids = itemIds.is_object() ? itemIds : nlohmann::json::object();
    for (const char* table : {"bases", "legendaries", "affixes"})
        if (!ids[table].is_object()) ids[table] = nlohmann::json::object();
    for (const Item& it : items) {
        if (it.slot.empty()) {
            out.push_back({it.slot, nullptr, {slotNote(it) + ": unknown slot, left out"}});
            continue;
        }
        const std::string key = std::to_string(it.base);
        if (!it.legendary && !ids["bases"].contains(key)) {
            out.push_back({it.slot, nullptr, {slotNote(it) + ": unknown base (game id " + key + ")"}});
            continue;
        }
        toppedRanges = 0;
        Imported item = it.legendary ? legendaryItem(it, data, ids) : craftedItem(it, ids["bases"][key], data, ids);
        // A rolled line the log wrote without its values (the owner's belt, 2026-10-30) was set to the top of its tier.
        if (toppedRanges > 0 && item.craft.is_object())
            item.notes.push_back(slotNote(it) + ": the game's log has no rolls for " + std::to_string(toppedRanges) +
                                 (toppedRanges == 1 ? " value" : " values") +
                                 ", set to the top of the tier; check the item, or re-import after opening it in game");
        out.push_back(std::move(item));
    }
    for (std::size_t i = 0; i < out.size(); ++i) out[i].energy = items[i].energy;
    return out;
}

namespace {

// Every node named `key` in the dumps, in log order.
void findAll(const Node& n, const std::string& key, std::vector<const Node*>& out) {
    if (n.key == key) out.push_back(&n);
    for (const Node& k : n.kids) findAll(k, key, out);
}

const Node* findLast(const std::vector<Node>& dumps, const std::string& key) {
    std::vector<const Node*> all;
    for (const Node& d : dumps) findAll(d, key, all);
    return all.empty() ? nullptr : all.back();
}

// The game writes at most 30 entries of a list and then "+31+...".
bool cutOff(const Node& list) {
    for (const Node& k : list.kids)
        if (k.key == "..." || k.get("...")) return true;
    return false;
}

// A talent page's board from the game's career id. The six gods are 1-6 and each god's four boards are
// god * 10 + 1..4, both in tlidb's order, which talent_boards.json keeps (ASSUMED from the owner's character:
// 3 Goddess of Knowledge, 34 Prophet, 53 Warlock, 54 Lich).
const nlohmann::json* boardOf(const nlohmann::json& boards, long long career) {
    long long index = -1;
    if (career >= 1 && career <= 6) index = career - 1;
    else if (const long long god = career / 10, k = career % 10; god >= 1 && god <= 6 && k >= 1 && k <= 4)
        index = 6 + (god - 1) * 4 + (k - 1);
    return index >= 0 && index < static_cast<long long>(boards.size()) ? &boards[static_cast<std::size_t>(index)] : nullptr;
}

const char* kPageSlots[] = {"main", "sub", "advanced", "advanced"};

// Prism and Fate texts compared without tlidb's " | " line breaks and any spacing (an id's text can have "Weapon 's"
// where the card has "Weapon's", the owner's Towering Presence prism, 2026-10-28).
std::string flat(const std::string& s) {
    std::string out;
    for (char c : s)
        if (c != '|' && !std::isspace(static_cast<unsigned char>(c))) out += c;
    return out;
}

// An installed Ethereal Prism ("prismInfo": its place as a talent id, and the item). BaseAffix is the base affix and
// Prefix 1-3 the crafted slots, each matched by text against prisms.json (ids through item_ids.json "prisms"). The
// result goes through the prism crafter, so it reads as one crafted by hand. Rarity: legendary when it has a slot 3
// effect, else rare (ASSUMED; the log's RareValue 100 is not read).
nlohmann::json prismOf(const Node& prismInfo, const nlohmann::json& prisms, const nlohmann::json& ids, const std::string& page,
                       std::vector<std::string>& notes) {
    const long long at = toId(prismInfo.val("geniusId"));
    const std::string where = page + "'s Ethereal Prism";
    const Node* item = prismInfo.get("item");
    if (!item || !ids.contains("prisms") || prisms.is_null()) {
        notes.push_back(page + ": add its Ethereal Prism by hand, at column " + std::to_string(at / 10000 % 100) + ", row " +
                        std::to_string(at / 100 % 100) + (ids.contains("prisms") ? "" : " (item_ids.json has no prism ids)"));
        return nullptr;
    }
    const nlohmann::json& texts = ids["prisms"];
    nlohmann::json partial = {{"rarity", "rare"}, {"lines", nlohmann::json::array()}};
    auto unknown = [&](const char* what, long long id, const std::string& text) {
        notes.push_back(where + ": " + what + " " + std::to_string(id) +
                        (text.empty() ? " is not on tlidb" : " (\"" + text + "\") is not in prisms.json") + ", left out");
    };
    for (const Affix& a : affixes(*item, "BaseAffix")) {
        const std::string text = idText(texts, a.id);
        bool found = false;
        for (const auto& b : prisms["base"])
            if (!text.empty() && flat(b.value("text", "")) == flat(text)) {
                partial["base_text"] = b.value("text", "");
                partial["base_values"] = a.values;
                found = true;
            }
        if (!found) unknown("base affix", a.id, text);
    }
    // The implicit 1204509011 is the card's "Effect Area: 1x1 Rectangle" (owner's Spell Ripple prism, 2026-10-27), the
    // area before a slot affix expands it; it has no effect of its own.
    for (const Affix& a : affixes(*item, "BaseAttrAffix"))
        if (a.id != 1204509011) unknown("implicit affix", a.id, idText(texts, a.id));
    static const std::regex kArea(R"(expands to (\d+x\d+))");
    for (const Affix& a : affixes(*item, "Prefix")) {
        const std::string text = idText(texts, a.id);
        std::smatch m;
        bool found = false;
        if (std::regex_search(text, m, kArea)) {
            partial["area"] = m[1].str();
            found = true;
        }
        for (const auto& s : prisms["slot2"])
            if (!found && !text.empty() && flat(s.get<std::string>()) == flat(text)) {
                partial["slot2_text"] = s.get<std::string>();
                partial["slot2_values"] = fit(a.values, text);
                found = true;
            }
        for (const auto& s : prisms["slot3"])
            if (!found && !text.empty() && flat(s.value("text", "")) == flat(text)) {
                partial["slot3_text"] = s.value("text", "");
                partial["slot3_values"] = fit(a.values, text);
                partial["rarity"] = "legendary";
                found = true;
            }
        if (!found) unknown("affix", a.id, text);
    }
    nlohmann::json prism = PrismDialog(prisms, partial).prism();
    prism["slot"] = {at / 10000 % 100 - 1, at / 100 % 100 - 1};
    return prism;
}

// An Inverse Image's fixed affix: which reflected effect it is, by its id without the last digit (the game's tier digit).
// The owner's first one was 1224626031/41/21 (micro, medium, legendary), their 2026-12-04 one 1224626001/11/21 (+3%
// micro, +71% medium, +50% legendary on its hover). Another id of the family (Killer_Sage_forking's Medium 63% came in
// under one) goes by its place in the list, which is micro, medium, legendary in every log so far; `place` is from 0.
// Empty if not one.
std::string inverseKey(long long id, std::size_t place) {
    switch (id / 10) {
        case 122462600: case 122462603: return "micro";
        case 122462601: case 122462604: return "medium";
        case 122462602: return "legendary";
        default: break;
    }
    static const char* kInPlace[] = {"micro", "medium", "legendary"};
    return id / 1000 == 1224626 && place < 3 ? kInPlace[place] : std::string();
}

// `hidden` gets, for a page the log cut off, each left-off talent's cell the board's rules allow points in; it is empty
// when the page was written in full.
nlohmann::json talentPage(const Node& info, const nlohmann::json& board, std::size_t page, const nlohmann::json& prisms,
                          const nlohmann::json& ids, std::vector<std::string>& notes, std::vector<std::string>& hidden,
                          bool& cut) {
    const std::string name = board.value("name", "");
    nlohmann::json nodes = nlohmann::json::array();
    // An Inverse Image sits in the prism's place; its fixed affixes are the reflected Micro (1224626031), Medium
    // (1224626041) and Legendary Medium (1224626021) talent effects (the owner's Inverse Image, 2026-10-28: the hover
    // lists them in that order, and tlidb names the first two).
    const Node* inverseItem = nullptr;
    std::optional<std::pair<long long, long long>> inverseSlot;
    if (const Node* prism = info.get("prismInfo"); prism && prism->get("item"))
        for (const Affix& a : affixes(*prism->get("item"), "FixedBaseAffix"))
            if (!inverseKey(a.id, 0).empty()) {
                inverseItem = prism->get("item");
                const long long at = toId(prism->val("geniusId"));
                inverseSlot = std::pair{at / 10000 % 100 - 1, at / 100 % 100 - 1};
            }
    if (const Node* list = info.get("geniusList")) {
        std::set<std::pair<long long, long long>> listed;
        for (const Node& g : list->kids) {
            const Node* pos = g.get("position");
            if (!pos) continue;
            // The log's x is the board's row and y its column, both from 1.
            const long long col = toId(pos->val("y")) - 1, row = toId(pos->val("x")) - 1;
            listed.insert({col, row});
            const long long points = toId(g.val("point"));
            if (points <= 0) continue;
            const bool exists = std::any_of(board["nodes"].begin(), board["nodes"].end(), [&](const nlohmann::json& n) {
                return n.value("col", -1LL) == col && n.value("row", -1LL) == row;
            });
            // A talent in an Inverse Image's reflected area ("isMapping") is listed at its own cell with the reflected
            // talent's id; it counts even where the page has no node (owner's Elementalist page, 2026-10-28).
            if (exists || g.val("isMapping") == "true") nodes.push_back({col, row, points});
            else notes.push_back(name + ": talent at column " + std::to_string(col + 1) + ", row " + std::to_string(row + 1) + " left out");
        }
        // The game writes at most 30 of a page's talents. A left-off talent the board's rules keep empty (too few
        // points in the earlier columns, or a talent linking into it not full; the prism's place counts as full) has
        // no points; any other is named for the owner to check (columns and rows from 1, as the Talents tab shows).
        cut = cutOff(*list);
        if (cut) {
            std::map<std::pair<long long, long long>, long long> pointsAt;
            for (const auto& n : nodes) pointsAt[{n[0].get<long long>(), n[1].get<long long>()}] = n[2].get<long long>();
            std::pair<long long, long long> prismAt{-1, -1};
            if (const Node* prism = info.get("prismInfo"); prism && !prism->kids.empty()) {
                const long long id = toId(prism->val("geniusId"));
                prismAt = {id / 10000 % 100 - 1, id / 100 % 100 - 1};
            }
            auto full = [&](long long col, long long row) {
                if (std::pair{col, row} == prismAt) return true;
                for (const auto& n : board["nodes"])
                    if (n.value("col", -1LL) == col && n.value("row", -1LL) == row)
                        return pointsAt[{col, row}] >= n.value("max_points", 1LL);
                return false;
            };
            for (const auto& n : board["nodes"]) {
                const long long col = n.value("col", 0LL), row = n.value("row", 0LL);
                if (listed.contains({col, row})) continue;
                long long left = 0;
                for (const auto& [cell, pts] : pointsAt)
                    if (cell.first < col) left += pts;
                bool possible = left >= n.value("required_points", 0LL);
                for (const auto& link : board.value("links", nlohmann::json::array()))
                    if (link["to"][0] == col && link["to"][1] == row && !full(link["from"][0], link["from"][1])) possible = false;
                if (possible)
                    hidden.push_back("column " + std::to_string(col + 1) + ", row " + std::to_string(row + 1));
            }
            // An Inverse Image's reflected talents can sit where the board has no node, and the log lists them among
            // the page's talents (the owner's Elementalist page, 2026-10-28, lost column 1, row 4 that way). Each
            // reflected cell left off whose source has a talent is named, with the column requirement of the column it
            // is shown in (3 points a column).
            if (inverseSlot)
                for (long long c = inverseSlot->first - 1; c <= inverseSlot->first + 1; ++c)
                    for (long long r = inverseSlot->second - 1; r <= inverseSlot->second + 1; ++r) {
                        const long long tc = 6 - c, tr = 4 - r;
                        if (c < 0 || c > 6 || r < 0 || r > 4 || (tc == c && tr == r) || listed.contains({tc, tr})) continue;
                        const bool source = std::any_of(board["nodes"].begin(), board["nodes"].end(), [&](const nlohmann::json& n) {
                            return n.value("col", -1LL) == c && n.value("row", -1LL) == r;
                        });
                        long long left = 0;
                        for (const auto& [cell, pts] : pointsAt)
                            if (cell.first < tc) left += pts;
                        if (source && left >= 3 * tc)
                            hidden.push_back("column " + std::to_string(tc + 1) + ", row " + std::to_string(tr + 1) + " (reflected)");
                    }
        }
    }
    // Core talents: the id's last four digits are the tier (by required points, from 1) and the option in it.
    std::vector<long long> tiers;
    for (const auto& c : board["core_talents"]) tiers.push_back(c.value("required_points", 0LL));
    std::sort(tiers.begin(), tiers.end());
    tiers.erase(std::unique(tiers.begin(), tiers.end()), tiers.end());
    std::map<long long, std::string> cores;
    if (const Node* bonus = info.get("bonusGeniusInfo"))
        for (const Node& b : bonus->kids) {
            const long long id = b.get("value") ? toId(b.get("value")->val("geniusId")) : 0;
            const long long tier = id / 1000 % 10, option = id / 100 % 10;
            std::string core;
            long long seen = 0;
            for (const auto& c : board["core_talents"])
                if (tier >= 1 && tier <= static_cast<long long>(tiers.size()) &&
                    c.value("required_points", 0LL) == tiers[static_cast<std::size_t>(tier - 1)] && ++seen == option)
                    core = c.value("name", "");
            if (core.empty()) notes.push_back(name + ": core talent " + std::to_string(id) + " left out");
            else cores[toId(b.val("key"))] = core;
        }
    nlohmann::json core = nlohmann::json::array();
    for (const auto& [_, c] : cores) core.push_back(c);
    nlohmann::json out = {{"board", board.value("slug", "")}, {"slot", kPageSlots[std::min<std::size_t>(page, 3)]}, {"core", core},
                          {"nodes", nodes}};
    // The prism's place is a talent id (y and x, from 1). A replacement core talent is the page's only core option
    // (as installing it in the Talents tab does).
    // An Inverse Image (found above) sits in the same place.
    if (inverseItem) {
        nlohmann::json inverse = {{"slot", {inverseSlot->first, inverseSlot->second}}};
        std::size_t place = 0;
        for (const Affix& a : affixes(*inverseItem, "FixedBaseAffix")) {
            const std::string key = inverseKey(a.id, place++);
            if (!key.empty() && !a.values.empty() && !inverse.contains(key)) inverse[key] = a.values[0];
            else notes.push_back(name + ": Inverse Image affix " + std::to_string(a.id) + (key.empty() ? " not known" : " has no value") +
                                 ", left out");
        }
        for (const char* key : {"micro", "medium", "legendary"})
            if (!inverse.contains(key)) notes.push_back(name + ": Inverse Image's " + key + " effect not in the log; set it on the page");
        out["inverse"] = inverse;
        return out;
    }
    if (const Node* prism = info.get("prismInfo"); prism && !prism->kids.empty())
        if (nlohmann::json p = prismOf(*prism, prisms, ids, name, notes); p.is_object()) {
            if (p.contains("core") && !core.empty()) out["core"] = nlohmann::json::array({p["core"]});
            out["prism"] = p;
        }
    return out;
}

void findWithKey(const Node& n, const std::string& key, std::vector<const Node*>& out) {
    if (n.get(key)) out.push_back(&n);
    for (const Node& k : n.kids) findWithKey(k, key, out);
}

// A line's ranges replaced by values ("+(23–25)%" -> "+25%"), whole numbers without a decimal point.
std::string resolve(const std::string& text, const std::vector<double>& values) {
    static const std::regex kRange(R"(\((-?[0-9.]+)\s*(?:\xE2\x80\x93|-)\s*(-?[0-9.]+)\))");
    std::string out;
    std::size_t i = 0, last = 0;
    for (auto it = std::sregex_iterator(text.begin(), text.end(), kRange); it != std::sregex_iterator(); ++it, ++i) {
        out += text.substr(last, static_cast<std::size_t>(it->position()) - last);
        const double v = i < values.size() ? values[i] : std::max(std::stod((*it)[1].str()), std::stod((*it)[2].str()));
        std::ostringstream num;
        num << v;
        out += num.str();
        last = static_cast<std::size_t>(it->position() + it->length());
    }
    return out + text.substr(last);
}

bool isCanvasName(const std::string& name) { return name.ends_with("(Noble)") || name.ends_with("(Magnificent)"); }

nlohmann::json skillEntry(const SkillItem& s, const std::string& name, const nlohmann::json& card) {
    nlohmann::json e = {{"name", name}};
    if (isCanvasName(name)) {
        // Its gem level is its star count (the owner's 5-star supports log Level 5), and the last digit of its
        // affix id the tier (T0: the owner's 30% Frost Barb, inside tlidb's T0 range).
        e["stars"] = std::clamp(s.level > 0 ? s.level : 5, 1, 5);
        std::string tier = canvasTier(card, nlohmann::json::object());
        if (!s.affixIds.empty())
            for (const auto& t : card.value("tiers", nlohmann::json::array()))
                if (t.value("tier", "") == std::to_string(s.affixIds.front() % 10)) tier = t.value("tier", "");
        auto joinedFor = [&card](const std::string& t) {
            std::string joined;
            for (const auto& l : canvasLines(card, t)) joined += (joined.empty() ? "" : " | ") + l;
            return joined;
        };
        // A roll outside the id's tier range goes to the tier whose range holds it.
        if (!s.rolls.empty() && !fits(s.rolls, joinedFor(tier)))
            for (const auto& t : card.value("tiers", nlohmann::json::array()))
                if (fits(s.rolls, joinedFor(t.value("tier", "")))) {
                    tier = t.value("tier", "");
                    break;
                }
        if (!tier.empty()) e["tier"] = tier;
        const std::vector<std::string> templ = canvasLines(card, tier);
        const std::string joined = joinedFor(tier);
        const bool read = !s.rolls.empty() && fits(s.rolls, joined);
        if (!read) e["_keep"] = true;   // rolls not read: the build's own, or the top of each range
        const std::vector<double> values = read ? fit(s.rolls, joined) : fit({}, joined);
        nlohmann::json lines = nlohmann::json::array();
        std::size_t used = 0;
        for (const auto& t : templ) {
            const std::size_t n = ranges(t).size();
            lines.push_back(resolve(t, std::vector<double>(values.begin() + static_cast<long>(used),
                                                           values.begin() + static_cast<long>(used + n))));
            used += n;
        }
        e["values"] = values;
        e["lines"] = lines;
    } else if (card.contains("tiers")) {
        // An Activation Medium: each affix is one line at its own tier (the id's last digit, owner). It goes to the
        // line group whose range at that tier holds its value; an affix with no value (Perpetual Motion's "Always
        // attempts to trigger the supported skill") to a group whose line has no range. An affix id is 7710 + the
        // medium's number + its line + its tier; the bonus is line 2 for Duration (owner: all of their Perpetual Motions,
        // 2026-10-28) and line 1 for Cooldown Recovery Speed (ASSUMED: the other one). Otherwise the build's own bonus
        // is kept ("_bonus").
        const std::vector<tob::MediumGroup> groups = tob::mediumGroups(card);
        std::vector<std::string> lineTiers;
        for (const auto& g : groups) lineTiers.push_back(g.tiers.empty() ? std::string() : g.tiers.back());
        std::map<int, std::vector<double>> groupValues;
        std::string bonus;
        bool allPlaced = !s.affixes.empty();
        for (const Affix& a : s.affixes) {
            const std::string tier = std::to_string(a.id % 10);
            bool placed = false;
            for (std::size_t g = 0; g < groups.size() && !placed; ++g) {
                if (groupValues.contains(static_cast<int>(g))) continue;
                nlohmann::json probe = {{"line_tiers", nlohmann::json::array()}};
                for (std::size_t k = 0; k < groups.size(); ++k) probe["line_tiers"].push_back(k == g ? tier : lineTiers[k]);
                for (const char* choice : {"cooldown", "duration"}) {
                    probe["bonus"] = choice;
                    for (const tob::MediumLine& l : tob::mediumTemplate(card, probe))
                        if (l.group == static_cast<int>(g) && std::find(groups[g].tiers.begin(), groups[g].tiers.end(), tier) != groups[g].tiers.end() &&
                            (a.values.empty() ? ranges(l.text).empty() : !ranges(l.text).empty() && fits(a.values, l.text)))
                            placed = true;
                    if (placed) break;
                }
                if (placed) {
                    lineTiers[g] = tier;
                    groupValues[static_cast<int>(g)] = a.values;
                    if (groups[g].key == "bonus") bonus = a.id / 10 % 10 == 2 ? "duration" : a.id / 10 % 10 == 1 ? "cooldown" : "";
                }
            }
            allPlaced = allPlaced && placed;
        }
        if (!allPlaced) {
            e["_keep"] = true;   // rolls not read: the build's own
        } else {
            e["line_tiers"] = lineTiers;
            // Only a medium with a "<Cooldown Recovery Speed or Duration Bonus>" choice has a bonus to ask about.
            const bool hasBonus = std::ranges::any_of(groups, [](const tob::MediumGroup& g) { return g.key == "bonus"; });
            if (hasBonus) {
                if (bonus.empty()) e["_bonus"] = true;
                e["bonus"] = bonus.empty() ? "cooldown" : bonus;
                if (bonus == "cooldown") e["_cooldown_assumed"] = true;
            }
            nlohmann::json values = nlohmann::json::array();
            for (const tob::MediumLine& l : tob::mediumTemplate(card, e)) {
                const auto vs = groupValues.contains(l.group) ? fit(groupValues[l.group], l.text) : fit({}, l.text);
                for (double v : vs) values.push_back(v);
            }
            e["values"] = values;
        }
    } else if (s.level > 0 && s.level != 20) {
        e["level"] = s.level;   // the build keeps "level" only when it is not 20 (skills go up to 21 in game)
    }
    return e;
}

}  // namespace

std::vector<SkillItem> equippedSkills(const std::string& text) {
    static const std::regex kChange(R"(ItemChange@ (\w+) Id=(\d+)_(\S+) BagNum=\d+ in PageId=-6 SlotId=(\d+))");
    std::map<int, SkillItem> bySlot;
    std::istringstream in(text);
    std::string line;
    std::smatch m;
    while (std::getline(in, line)) {
        if (line.find("GetPlayerData") != std::string::npos) bySlot.clear();   // a new login lists them all again
        if (line.find("ItemChange@") == std::string::npos || !std::regex_search(line, m, kChange)) continue;
        const int slot = std::stoi(m[4].str());
        if (m[1] == "Add" || m[1] == "Update") {
            SkillItem s;
            s.slot = slot;
            s.id = toId(m[2].str());
            s.uid = m[2].str() + "_" + m[3].str();
            bySlot[slot] = s;
        } else {
            bySlot.erase(slot);
        }
    }
    // Levels and affixes: the item records in the dumps (any of them, as long as the game did not cut it).
    std::map<std::string, const Node*> records;
    const std::vector<Node> dumps = parseDumps(text);
    std::vector<const Node*> withBase;
    for (const Node& d : dumps) findWithKey(d, "BaseId", withBase);
    for (const Node* n : withBase) records[n->val("Id")] = n;
    std::vector<SkillItem> out;
    for (auto& [_, s] : bySlot) {
        if (auto r = records.find(s.uid); r != records.end()) {
            s.level = static_cast<int>(toId(r->second->val("Level")));
            for (const Affix& a : affixes(*r->second, "Prefix")) {
                s.affixIds.push_back(a.id);
                s.affixes.push_back(a);
                s.rolls.insert(s.rolls.end(), a.values.begin(), a.values.end());
            }
        }
        out.push_back(s);
    }
    return out;
}

namespace {

nlohmann::json importSkills(const std::vector<SkillItem>& items, const nlohmann::json& skillData, std::vector<std::string>& notes) {
    std::map<long long, std::string> nameById;
    std::map<long long, std::string> moduleVariant;   // a Module's Ultimate or Single-affix id: its variant
    for (const auto& [name, card] : skillData.items()) {
        if (card.contains("id")) nameById[card.value("id", 0LL)] = name;
        for (const char* variant : {"ultimate", "single"})
            if (const long long id = card.value("variant_ids", nlohmann::json::object()).value(variant, 0LL)) {
                nameById[id] = name;
                moduleVariant[id] = variant;
            }
    }
    const nlohmann::json emptySupports = nlohmann::json::array({nullptr, nullptr, nullptr, nullptr, nullptr});
    nlohmann::json active = nlohmann::json::array({nullptr, nullptr, nullptr, nullptr, nullptr});
    nlohmann::json passive = nlohmann::json::array({nullptr, nullptr, nullptr, nullptr});
    std::vector<std::string> unleveled;
    auto skillAt = [&](int slot, int& support) -> nlohmann::json* {
        if (slot >= 1 && slot <= 5) {
            support = 0;
            return &active[static_cast<std::size_t>(slot - 1)];
        }
        if (slot >= 101 && slot <= 505 && slot % 100 >= 1 && slot % 100 <= 5) {
            support = slot % 100;
            return &active[static_cast<std::size_t>(slot / 100 - 1)];
        }
        if (slot >= 1001 && slot <= 1024) {
            support = (slot - 1001) % 6;
            return &passive[static_cast<std::size_t>((slot - 1001) / 6)];
        }
        return nullptr;
    };
    // The skills first, so their supports find them.
    std::vector<SkillItem> ordered = items;
    std::stable_sort(ordered.begin(), ordered.end(), [&](const SkillItem& a, const SkillItem& b) {
        int sa = 0, sb = 0;
        skillAt(a.slot, sa);
        skillAt(b.slot, sb);
        return (sa == 0) > (sb == 0);
    });
    for (const SkillItem& s : ordered) {
        int support = 0;
        nlohmann::json* skill = skillAt(s.slot, support);
        const auto known = nameById.find(s.id);
        // Skills the game no longer has but a character can still hold (owner): left out without a note.
        static const std::set<long long> kLegacy = {7987};
        if (kLegacy.contains(s.id)) continue;
        if (!skill || known == nameById.end()) {
            notes.push_back("skill slot " + std::to_string(s.slot) + ": game skill " + std::to_string(s.id) +
                            " is not in our skill data, left out (a hero trait's Clockwork Core is added by the Hero tab)");
            continue;
        }
        const std::string& name = known->second;
        const bool levelCut = s.level == 0 && !isCanvasName(name) && !skillData[name].contains("tiers");
        if (levelCut) unleveled.push_back(name);
        nlohmann::json entry = skillEntry(s, name, skillData[name]);
        // The level set to 20 is a guess: marked so it stays one in the saved build and its codes (the engine lists it in
        // BuildState::filled); editing the level in the Skills tab drops the mark.
        if (levelCut) entry["level_guessed"] = true;
        if (entry.value("_cooldown_assumed", false)) {
            entry.erase("_cooldown_assumed");
            notes.push_back(name + ": its bonus was read as Cooldown Recovery Speed (the first part of its affix id; only the second, "
                                   "Duration, has been checked in game), check it");
        }
        if (support == 0) {
            const nlohmann::json supports = skill->is_object() ? (*skill)["supports"] : emptySupports;
            // A Synthetic Troop Module's random affixes are its Prefix ids (772000018 Haste Protocol); the Skills tab
            // names them from module_affixes.json.
            if (name.starts_with("Module:") && !s.affixIds.empty()) entry["module_affix_ids"] = s.affixIds;
            // Its variant comes from its id: Ultimate (3 affixes) or Single-affix (1).
            if (const auto v = moduleVariant.find(s.id); v != moduleVariant.end())
                entry[v->second == "ultimate" ? "module_ultimate" : "module_single"] = true;
            *skill = entry;
            (*skill)["supports"] = supports;
            if (skill >= &passive[0] && skill <= &passive[3]) (*skill)["enabled"] = true;
        } else {
            if (!skill->is_object()) *skill = {{"name", ""}, {"supports", emptySupports}};
            (*skill)["supports"][static_cast<std::size_t>(support - 1)] = entry;
        }
    }
    if (!unleveled.empty()) {
        std::string list;
        for (const auto& n : unleveled) list += (list.empty() ? "" : ", ") + n;
        notes.push_back("skill levels the game's log cut off, set to 20: " + list);
    }
    nlohmann::json out = {{"active", active}, {"passive", passive}};
    for (const auto& a : active)
        if (a.is_object() && !a.value("name", "").empty()) {
            out["main"] = a["name"];
            break;
        }
    return out;
}

}  // namespace

// The game writes the whole sheet at once (a stat appearing again starts the next one). Each is taken to belong to
// the hero the game last showed ("GetHeroShowResourceInfo HeroPurchaseId ==  8003"), as the log has no other marker.
std::vector<SheetValue> gameSheet(const std::string& text, long long hero) {
    static const std::regex kStat(R"(RoleAttrMgr@Attri\.Id\s+(.*\S)\s+(\d+)\s*$)");
    static const std::regex kValue(R"(\[(\d+)\] = (-?[0-9.]+(?:e[-+]?\d+)?))");
    static const std::regex kHero(R"(GetHeroShowResourceInfo HeroPurchaseId ==\s*(\d+))");
    std::vector<SheetValue> out, current;
    std::set<long long> seen;
    long long shown = 0, currentHero = 0;
    std::size_t last = std::string::npos;   // the stat whose values come next
    auto close = [&] {
        if (!current.empty() && (hero == 0 || currentHero == hero)) out = current;
        current.clear();
        seen.clear();
    };
    std::istringstream in(text);
    std::string line;
    while (std::getline(in, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        std::smatch m;
        const std::size_t at = line.find("RoleAttrMgr@");
        if (at == std::string::npos) {
            if (std::regex_search(line, m, kHero)) shown = toId(m[1].str());
            continue;
        }
        if (std::regex_search(line, m, kStat)) {
            const long long id = toId(m[2].str());
            if (seen.contains(id)) close();
            if (current.empty()) currentHero = shown;
            seen.insert(id);
            last = current.size();
            current.push_back({m[1].str(), id, {}});
        } else if (last != std::string::npos && line.compare(at, 13, "RoleAttrMgr@[") == 0) {
            const std::string rest = line.substr(at);
            for (auto it = std::sregex_iterator(rest.begin(), rest.end(), kValue); it != std::sregex_iterator(); ++it)
                current[last].values.push_back(std::stod((*it)[2].str()));
            last = std::string::npos;
        }
    }
    close();
    return out;
}

Character importCharacter(const std::string& text, const nlohmann::json& skills, const nlohmann::json& boards,
                          const nlohmann::json& heroTraits, const nlohmann::json& itemIds, const nlohmann::json& prisms,
                          const nlohmann::json& revivals) {
    Character out;
    if (const auto equipped = equippedSkills(text); !equipped.empty()) out.skills = importSkills(equipped, skills, out.skillNotes);
    const std::vector<Node> dumps = parseDumps(text);

    // The login dump's player record: "+HeroPurchaseId [8003]", "+Level [97]", ...
    std::vector<const Node*> players;
    for (const Node& d : dumps) findWithKey(d, "HeroPurchaseId", players);
    for (const Node* p : players)
        if (p->get("Level") && p->get("HeroId")) {
            out.level = static_cast<int>(toId(p->val("Level")));
            out.heroId = toId(p->val("HeroPurchaseId"));
        }

    if (const Node* genius = findLast(dumps, "geniusInfos"); genius && genius->get("info")) {
        // Pages in the character's order (GeniusCareerId), else the order the log lists them.
        std::vector<const Node*> pages;
        for (const Node& p : genius->get("info")->kids) pages.push_back(&p);
        if (const Node* order = findLast(dumps, "GeniusCareerId")) {
            std::vector<const Node*> ordered;
            for (const Node& c : order->kids)
                for (const Node* p : pages)
                    if (p->val("geniusCareerId") == c.value) ordered.push_back(p);
            if (ordered.size() == pages.size()) pages = ordered;
        }
        out.talents = nlohmann::json::array();
        std::vector<std::pair<std::string, std::vector<std::string>>> cutPages;   // a cut page's name and its doubtful cells
        for (const Node* p : pages) {
            const long long career = toId(p->val("geniusCareerId"));
            const nlohmann::json* board = boardOf(boards, career);
            if (!board) {
                out.talentNotes.push_back("talent page " + std::to_string(career) + ": unknown board, left out");
                continue;
            }
            bool cut = false;
            std::vector<std::string> hidden;
            out.talents.push_back(talentPage(*p, *board, out.talents.size(), prisms, itemIds, out.talentNotes, hidden, cut));
            if (cut && !hidden.empty()) cutPages.push_back({board->value("name", ""), hidden});
        }
        // The log never gives a page's total, but the level gives the character's points. A warning only when some
        // points are not in the log and a cut-off page has talents the board's rules let hold them (owner, 2026-10-28):
        // otherwise those points are unspent.
        long long shown = 0;
        for (const auto& page : out.talents)
            for (const auto& n : page["nodes"]) shown += n[2].get<long long>();
        const long long missing = out.level > 0 ? TalentEditor::availablePoints(out.level) - shown : -1;
        if (missing > 0)
            for (const auto& [page, cells] : cutPages) {
                std::string where;
                for (std::size_t i = 0; i < cells.size(); ++i)
                    where += (i == 0 ? "" : i + 1 == cells.size() ? " or " : ", ") + cells[i];
                const bool one = missing == 1;
                out.talentNotes.push_back(page + ": the game's log lists only a page's first 30 talents, and " + std::to_string(missing) +
                                          (one ? " point isn't in it; it" : " points aren't in it; they") + " may be on " +
                                          (cells.size() == 1 ? "the talent at " : "the talents at ") + where + ". Check " +
                                          (cells.size() == 1 ? "it" : "them") + " in the Talents tab");
            }
    } else if (out.level > 0) {
        // The game does not write the pages at every login (the owner's log of 2026-10-28 had two logins without them),
        // and for some characters it cuts the whole section at every login ("+geniusInfos+...", the owner's second
        // character, 2026-10-28). `genius` is the if's own: the section, or null.
        out.talentNotes.push_back(genius && cutOff(*genius)
                                      ? "the game's log cut this character's talent pages (it writes only so much at a login), "
                                        "so the build's pages were kept; set them in the Talents tab"
                                      : "the game's log left out the talent pages (it writes only so much of a character, and "
                                        "what it leaves out stays the same until the game restarts), so the build's pages "
                                        "were kept; restart the game, log in and import, or set them in the Talents tab");
    }

    // The game writes picked traits two ways: a linked tree's "treeActivatedNodes" (each pick with its Hero Memory
    // slot), or another tree's "pointOverView" "activeId" (the picked ids only; the owner's Bing, 2026-10-28). The
    // later one is the character's.
    std::size_t treeAt = 0, idsAt = 0;
    const Node* active = nullptr;
    const Node* activeIds = nullptr;
    for (std::size_t d = 0; d < dumps.size(); ++d) {
        std::vector<const Node*> found;
        findAll(dumps[d], "treeActivatedNodes", found);
        if (!found.empty()) std::tie(treeAt, active) = std::pair{d, found.back()};
        found.clear();
        findAll(dumps[d], "pointOverView", found);
        for (const Node* f : found)
            if (const Node* ids = f->get("activeId")) std::tie(idsAt, activeIds) = std::pair{d, ids};
    }
    if (activeIds && (!active || idsAt > treeAt)) {
        const nlohmann::json* tree = nullptr;
        std::vector<const nlohmann::json*> picked;
        for (const Node& a : activeIds->kids)
            for (const auto& t : heroTraits)
                for (const auto& n : t["nodes"])
                    if (n.value("id", 0LL) == toId(a.value)) {
                        tree = &t;
                        picked.push_back(&n);
                    }
        if (tree) {
            // Each pick goes to its level group (45, 60, 75). A level holding two node groups (ids sharing id / 10;
            // Creative Genius) takes one of each: the lower group is the first pick, as the Hero tab lists them.
            std::vector<long long> levels;
            for (const auto& n : (*tree)["nodes"])
                if (n.value("required_level", 0LL) > 1) levels.push_back(n.value("required_level", 0LL));
            std::sort(levels.begin(), levels.end());
            levels.erase(std::unique(levels.begin(), levels.end()), levels.end());
            nlohmann::json picks = nlohmann::json::array({"", "", ""}), second = picks;
            for (const nlohmann::json* n : picked) {
                const long long level = n->value("required_level", 0LL);
                const auto at = std::find(levels.begin(), levels.end(), level);
                if (at == levels.end()) continue;   // the base trait
                const auto i = static_cast<std::size_t>(at - levels.begin());
                if (i >= 3) {
                    out.heroNotes.push_back("trait " + n->value("name", "") + ": past the third level group, left out");
                    continue;
                }
                long long lowest = std::numeric_limits<long long>::max();
                for (const auto& m : (*tree)["nodes"])
                    if (m.value("required_level", 0LL) == level) lowest = std::min(lowest, m.value("id", 0LL) / 10);
                (n->value("id", 0LL) / 10 == lowest ? picks : second)[i] = n->value("name", "");
            }
            out.hero = tree->value("hero", "");
            out.traits = {{"tree", tree->value("slug", "")}, {"picks", picks}, {"picks_b", second}};
        } else if (!activeIds->kids.empty()) {
            out.heroNotes.push_back("hero traits: unknown trait ids, left out");
        }
    } else if (active) {
        const nlohmann::json* tree = nullptr;
        std::map<long long, const nlohmann::json*> nodeById;
        for (const Node& a : active->kids) {
            const long long id = toId(a.val("node_id"));
            for (const auto& t : heroTraits)
                for (const auto& n : t["nodes"])
                    if (n.value("id", 0LL) == id) {
                        tree = &t;
                        nodeById[id] = &n;
                    }
        }
        if (tree) {
            out.hero = tree->value("hero", "");
            nlohmann::json picks = nlohmann::json::array({"", "", ""}), second = picks;
            for (const Node& a : active->kids) {
                const long long id = toId(a.val("node_id")), slot = toId(a.val("matched_slot"));
                if (!nodeById.contains(id) || nodeById[id]->value("required_level", 0) <= 1) continue;   // the base trait
                if (slot < 1 || slot > 3) {
                    out.heroNotes.push_back("trait " + nodeById[id]->value("name", "") + ": no Hero Memory slot, left out");
                    continue;
                }
                // A level that offers two node groups (Creative Genius) takes one of each from the same memory.
                const std::size_t i = static_cast<std::size_t>(slot - 1);
                (picks[i] == "" ? picks : second)[i] = nodeById[id]->value("name", "");
            }
            out.traits = {{"tree", tree->value("slug", "")}, {"picks", picks}, {"picks_b", second}};
        } else if (!active->kids.empty()) {
            out.heroNotes.push_back("hero traits: unknown trait ids, left out");
        }
    }
    if (!out.traits.is_object() && out.level > 0) {
        // The game writes the picked traits only at some logins (the owner's Bing and Youga logs of 2026-10-28 had none).
        // The hero still comes from the login record's HeroPurchaseId (hero_ids_owner.json, as itemIds "heroes"); the
        // build's picks stay when it has the same trait tree.
        const std::string key = std::to_string(out.heroId);
        const nlohmann::json* tree = nullptr;
        if (itemIds.contains("heroes") && itemIds["heroes"].contains(key))
            for (const auto& t : heroTraits)
                if (t.value("slug", "") == itemIds["heroes"][key].get<std::string>()) tree = &t;
        if (tree) {
            out.hero = tree->value("hero", "");
            out.traits = {{"tree", tree->value("slug", "")}, {"picks", {"", "", ""}}, {"picks_b", {"", "", ""}}, {"_unpicked", true}};
        }
        out.heroNotes.push_back(tree ? "hero traits: the game's log has no picked traits (none picked yet, or not written at this "
                                       "login); the build's picks stay if it has the same trait tree, else pick them in the Hero tab"
                                     : "hero traits: the game's log has no picked traits (none picked yet, or not written at this "
                                       "login), so the build's were kept; pick them in the Hero tab");
    }

    // Hero Memory levels set the picks' trait levels. Slot index 1-3 is taken as Origin, Discipline, Progress
    // (ASSUMED: the owner's memories are bases 71001-71003 in that order).
    // Their affixes: BaseAttrAffix is the base stat (4031NN501: NN 1-15, the type's base stat (NN - 1) % 5; verified
    // on 03 Intelligence, 10 Max Energy Shield, 13 Movement Speed), BaseAffix the fixed affixes, Suffix the random
    // ones; an affix id's last two digits are its tier. Rarity is RareValue - 1 (ASSUMED: 5 -> Ultimate).
    static const nlohmann::json kNoIds = nlohmann::json::object();
    const nlohmann::json& memoryTexts = itemIds.contains("memories") ? itemIds["memories"] : kNoIds;
    // One memory's "memory" part as the Hero tab writes it, from its log "detail".
    auto readMemory = [&](const Node& memory, int level) {
        const Node* detail = &memory;
        nlohmann::json mem = {{"rarity", std::clamp(static_cast<int>(toId(detail->val("RareValue"))) - 1, 0, 4)},
                              {"level", level}, {"base", 0}};
        for (const Affix& a : affixes(*detail, "BaseAttrAffix")) {
            const long long nn = (a.id / 1000) % 100;
            if (nn >= 1 && nn <= 15) mem["base"] = (nn - 1) % 5;
            // Its value tells whether Memory Revival boosted it (the Hero tab checks, see refreshMemoryLines).
            if (!a.values.empty()) mem["logged_base"] = a.values[0];
        }
        // Memory Revival is the log's "Awaken": AwakenAffix is the Revived Affix, by its tlidb id ("Artificial Moon:
        // Origin" names the "[Artificial Moon: Origin] ..." line; untagged ones are the whole line).
        for (const Affix& a : affixes(*detail, "AwakenAffix")) {
            const std::string text = idText(itemIds.contains("affixes") ? itemIds["affixes"] : kNoIds, a.id);
            const std::string line = findBlend(revivals.is_array() ? revivals : nlohmann::json::array(), text);
            if (line.empty()) {
                out.heroNotes.push_back(std::string("Memory Revival affix ") + std::to_string(a.id) +
                                        (text.empty() ? "" : " (" + text + ")") + " is not in tlidb's list; set it on the Hero tab");
                continue;
            }
            mem["revival"] = {{"text", line}, {"values", ranges(line).empty() ? std::vector<double>{} : fit(a.values, line)}};
        }
        for (auto [key, logKey] : {std::pair{"fixed", "BaseAffix"}, std::pair{"random", "Suffix"}}) {
            mem[key] = nlohmann::json::array();
            for (const Affix& a : affixes(*detail, logKey)) {
                const std::string line = idText(memoryTexts, a.id);
                if (line.empty()) {
                    // Memory Revival can raise an affix a tier past what tlidb lists (owner: T0 Critical Strike
                    // Rating +128%, id 402155900). The same family's next tier names it; its value is the log's.
                    std::string lower;
                    for (long long up = 1; up <= 3 && lower.empty(); ++up) lower = idText(memoryTexts, a.id + up);
                    if (lower.empty() || a.id % 100 >= 9) {
                        mem[key].push_back({{"unknown", a.id}, {"values", a.values}});
                        continue;
                    }
                    const std::string family = familyKey(QString::fromStdString(lower)).toStdString();
                    std::string upgradedText;
                    std::size_t v = 0;
                    for (char ch : family) {
                        if (ch != '#') {
                            upgradedText += ch;
                            continue;
                        }
                        std::ostringstream num;
                        num << (v < a.values.size() ? a.values[v++] : 0.0);
                        upgradedText += num.str();
                    }
                    mem[key].push_back({{"family", family}, {"tier", std::to_string(a.id % 100)}, {"values", a.values},
                                        {"text", upgradedText}, {"upgraded", true}});
                    continue;
                }
                mem[key].push_back({{"family", familyKey(QString::fromStdString(line)).toStdString()},
                                    {"tier", std::to_string(a.id % 100)},
                                    {"values", ranges(line).empty() ? std::vector<double>{} : fit(a.values, line)}});
            }
        }
        return mem;
    };
    if (const Node* overview = findLast(dumps, "reminiscenceOverView"); overview && overview->get("reminiscence")) {
        out.memoryLevels.assign(3, 0);
        out.memories = nlohmann::json::array({nullptr, nullptr, nullptr});
        for (const Node& m : overview->get("reminiscence")->kids) {
            const long long index = toId(m.val("index"));
            const Node* detail = m.get("detail");
            if (index < 1 || index > 3) continue;
            if (!detail) {
                // An unlocked slot with no memory equipped (the owner's Sage, 2026-10-28).
                if (!cutOff(*overview->get("reminiscence"))) out.memoryLevels[static_cast<std::size_t>(index - 1)] = -1;
                continue;
            }
            const int level = static_cast<int>(toId(detail->val("ReminiscenceLevel")));
            out.memoryLevels[static_cast<std::size_t>(index - 1)] = level;
            if (memoryTexts.empty()) continue;
            out.memories[static_cast<std::size_t>(index - 1)] = readMemory(*detail, level);
        }
    }
    // The Base Trait slot a revived memory opens (Artificial Moon): "defaultReminis", its memory in "detail" (none:
    // the slot is empty). The type is the memory's BaseId, 71001-71003 as above.
    if (const Node* base = findLast(dumps, "defaultReminis")) {
        out.baseMemory = nlohmann::json::object();
        if (const Node* detail = base->get("detail"); detail && !memoryTexts.empty()) {
            const long long type = toId(detail->val("BaseId")) - 71001;
            const int level = static_cast<int>(toId(detail->val("ReminiscenceLevel")));
            if (type >= 0 && type <= 2)
                out.baseMemory = {{"type", type}, {"level", level}, {"memory", readMemory(*detail, level)}};
        }
    } else if (!out.memoryLevels.empty()) {
        // The memories are in the log and no Base Trait slot is: the character has none, so the build's goes (a build
        // started from a sample kept the sample's).
        out.baseMemory = nlohmann::json::object();
    }
    // Scent Bottle Ingredients (Sage): "customSkillSlots", one entry per bottle with its Active Skill slot ("id") and
    // its "materialSlots" (key = Ingredient slot, chooseOptionId = the pick). An option id's tens digit is the
    // Ingredient's place in its kind and its hundreds digit the kind (1 Damage, 2 Defense, 3 Functional, in tlidb's
    // order; owner's Sage, 2026-11-01: 1134 Scattered Spore, 1214 Resilient Moss, 1313 Husk). 4 Special is ASSUMED.
    if (const Node* bottles = findLast(dumps, "customSkillSlots")) {
        std::map<std::string, std::vector<std::string>> byKind;
        for (const auto& t : heroTraits)
            for (const auto& node : t.value("nodes", nlohmann::json::array())) {
                const nlohmann::json levels = node.value("levels", nlohmann::json::array());
                if (levels.empty()) continue;
                for (const auto& ing : levels[0].value("ingredients", nlohmann::json::array())) {
                    std::vector<std::string>& names = byKind[ing.value("kind", "")];
                    if (std::find(names.begin(), names.end(), ing.value("name", "")) == names.end())
                        names.push_back(ing.value("name", ""));
                }
            }
        static const char* kKinds[] = {"", "Damage Ingredient", "Defense Ingredient", "Functional Ingredient", "Special Ingredient"};
        const Node* list = bottles->get("customSkillSlots") ? bottles->get("customSkillSlots") : bottles;
        for (const Node& bottle : list->kids) {
            const int slot = static_cast<int>(toId(bottle.val("id")));
            const Node* materials = bottle.get("materialSlots");
            if (slot < 1 || !materials) continue;
            std::map<long long, std::string> picks;
            for (const Node& m : materials->kids) {
                const Node* value = m.get("value");
                const long long option = value ? toId(value->val("chooseOptionId")) : 0;
                if (!option) continue;
                const long long kind = (option / 100) % 10, place = (option / 10) % 10;
                const auto names = kind >= 1 && kind <= 4 ? byKind.find(kKinds[kind]) : byKind.end();
                if (names == byKind.end() || place < 1 || place > static_cast<long long>(names->second.size())) {
                    out.heroNotes.push_back("Scent Bottle Ingredient option " + std::to_string(option) +
                                            " is not one the app knows; pick it on the Scent Bottle tab");
                    continue;
                }
                picks[toId(m.val("key"))] = names->second[static_cast<std::size_t>(place - 1)];
            }
            std::vector<std::string>& names = out.ingredients[slot];
            for (const auto& [key, name] : picks) {
                if (key < 1 || key > 8) continue;
                if (names.size() < static_cast<std::size_t>(key)) names.resize(static_cast<std::size_t>(key));
                names[static_cast<std::size_t>(key - 1)] = name;
            }
        }
    }
    return out;
}

std::vector<std::string> applyCharacter(nlohmann::json& build, const Character& c) {
    std::vector<std::string> notes;
    if (c.level > 0) build["character_level"] = c.level;
    if (c.skills.is_object()) {
        // Supports whose rolls the log does not give ("_keep") take the build's own when the same skill had the
        // same support; passives keep their on/off switch, and the main skill stays when it is still equipped.
        const nlohmann::json old = build.value("skills", nlohmann::json::object());
        nlohmann::json skills = c.skills;
        for (const char* group : {"active", "passive"})
            for (std::size_t i = 0; i < skills[group].size(); ++i) {
                nlohmann::json& skill = skills[group][i];
                if (!skill.is_object()) continue;
                const nlohmann::json* before = nullptr;
                const nlohmann::json& oldGroup = old.contains(group) ? old[group] : nlohmann::json::array();
                for (const auto& o : oldGroup)
                    if (o.is_object() && o.value("name", "") == skill.value("name", "")) before = &o;
                if (before && before->contains("enabled")) skill["enabled"] = (*before)["enabled"];
                for (auto& sup : skill["supports"]) {
                    if (sup.is_object() && sup.value("_bonus", false)) {
                        // The bonus choice is not in the log: the build's own for the same medium on this skill.
                        sup.erase("_bonus");
                        bool kept = false;
                        if (before)
                            for (const auto& o : before->value("supports", nlohmann::json::array()))
                                if (o.is_object() && o.value("name", "") == sup.value("name", "")) {
                                    sup["bonus"] = o.value("bonus", "cooldown");   // no "bonus": the default
                                    kept = true;
                                }
                        if (!kept && skills.is_object())
                            notes.push_back(skill.value("name", "") + ": check " + sup.value("name", "") +
                                            "'s bonus (Cooldown Recovery Speed or Duration); the log does not say");
                    }
                    if (!sup.is_object() || !sup.value("_keep", false)) continue;
                    sup.erase("_keep");
                    bool kept = false;
                    if (before)
                        for (const auto& o : before->value("supports", nlohmann::json::array()))
                            if (o.is_object() && o.value("name", "") == sup.value("name", "")) {
                                sup = o;
                                kept = true;
                            }
                    if (!kept)
                        notes.push_back(skill.value("name", "") + ": set " + sup.value("name", "") +
                                        "'s rolls in the Skills tab (the log does not give them yet)");
                }
            }
        for (const auto& a : skills["active"])
            if (a.is_object() && a.value("name", "") == old.value("main", "")) skills["main"] = old["main"];
        // A Scent Bottle's Ingredients come with the Hero part, and the log may not give a Module's affixes: keep the
        // ones set for the same skill in the same slot.
        const nlohmann::json oldActive = old.value("active", nlohmann::json::array());
        for (std::size_t i = 0; i < skills["active"].size() && i < oldActive.size(); ++i) {
            nlohmann::json& a = skills["active"][i];
            if (!a.is_object() || !oldActive[i].is_object() || a.value("name", "") != oldActive[i].value("name", "")) continue;
            // A Module keeps the affixes set before only when the log gives none and its variant (from its id) is
            // the same.
            const bool sameVariant = a.value("module_ultimate", false) == oldActive[i].value("module_ultimate", false) &&
                                     a.value("module_single", false) == oldActive[i].value("module_single", false);
            if (oldActive[i].contains("ingredients")) a["ingredients"] = oldActive[i]["ingredients"];
            if (oldActive[i].contains("module_affixes") && !a.contains("module_affix_ids") && sameVariant)
                a["module_affixes"] = oldActive[i]["module_affixes"];
        }
        build["skills"] = skills;
    }
    if (c.talents.is_array() && !c.talents.empty()) build["talents"] = c.talents;
    if (c.traits.is_object()) {
        build["hero"] = c.hero;
        nlohmann::json traits = c.traits;
        if (traits.value("_unpicked", false)) {
            traits.erase("_unpicked");
            const nlohmann::json old = build.value("traits", nlohmann::json::object());
            if (old.value("tree", "") == traits.value("tree", "")) traits = old;
        }
        build["traits"] = traits;
    }
    // A memory takes its trait level as "trait_level_bonus": +1 at levels 30 and 50 (the Hero tab's rule, which then
    // also counts a "+2 Hero Trait Level" affix). Memories the log gives the affixes of are written whole; without
    // them, a memory whose affixes were entered by hand is left as it is.
    const char* memorySlots[] = {"Origin", "Discipline", "Progress"};
    const char* memoryNames[] = {"Memory of Origin", "Memory of Discipline", "Memory of Progress"};
    nlohmann::json& memories = build["hero_memories"];
    if (!memories.is_array()) memories = nlohmann::json::array();
    for (std::size_t i = 0; i < c.memoryLevels.size() && i < 3; ++i) {
        if (c.memoryLevels[i] < 0) {
            // No memory in this slot in game: the build's goes.
            const auto had = std::find_if(memories.begin(), memories.end(),
                                          [&](const nlohmann::json& m) { return m.value("slot", "") == memorySlots[i]; });
            if (had != memories.end()) {
                memories.erase(had);
                notes.push_back(std::string(memoryNames[i]) + ": no memory equipped in game, so the build's was removed");
            }
            continue;
        }
        if (c.memoryLevels[i] == 0) continue;
        nlohmann::json* entry = nullptr;
        for (auto& m : memories)
            if (m.value("slot", "") == memorySlots[i]) entry = &m;
        if (!entry) {
            memories.push_back({{"slot", memorySlots[i]}, {"name", memoryNames[i]}, {"lines", nlohmann::json::array()}});
            entry = &memories.back();
        }
        if (i < c.memories.size() && c.memories[i].is_object()) {
            // Rows the log names by an unknown id keep the build's own row at that place.
            nlohmann::json mem = c.memories[i];
            const nlohmann::json before = entry->value("memory", nlohmann::json::object());
            for (const char* key : {"fixed", "random"}) {
                nlohmann::json rows = nlohmann::json::array();
                const nlohmann::json oldRows = before.value(key, nlohmann::json::array());
                for (std::size_t r = 0; r < mem[key].size(); ++r) {
                    const nlohmann::json& row = mem[key][r];
                    if (!row.contains("unknown")) {
                        rows.push_back(row);
                    } else if (r < oldRows.size()) {
                        rows.push_back(oldRows[r]);
                        notes.push_back(std::string(memoryNames[i]) + ": " + (std::string(key) == "fixed" ? "fixed" : "random") +
                                        " affix " + std::to_string(row["unknown"].get<long long>()) +
                                        " is not on tlidb; kept the build's " + oldRows[r].value("family", "") + " row");
                    } else {
                        notes.push_back(std::string(memoryNames[i]) + ": set the " + key + " affix with id " +
                                        std::to_string(row["unknown"].get<long long>()) + " by hand (not on tlidb)");
                    }
                }
                mem[key] = rows;
            }
            // The log gives the memory whole, so its revival (or none) replaces the build's.
            if (mem.contains("revival")) (*entry)["revival"] = mem["revival"];
            else entry->erase("revival");
            mem.erase("revival");
            (*entry)["memory"] = mem;
        } else if (entry->contains("memory")) {
            continue;
        }
        (*entry)["trait_level_bonus"] = 1 + (c.memoryLevels[i] >= 30 ? 1 : 0) + (c.memoryLevels[i] >= 50 ? 1 : 0);
    }
    // Scent Bottle Ingredients go on the bottle's Active Skill slot, as the Scent Bottle tab keeps them.
    for (const auto& [slot, names] : c.ingredients) {
        const bool has = build.contains("skills") && build["skills"].is_object() && build["skills"].contains("active") &&
                         build["skills"]["active"].is_array() && slot <= static_cast<int>(build["skills"]["active"].size()) &&
                         build["skills"]["active"][slot - 1].is_object();
        if (!has) {
            notes.push_back("Scent Bottle Ingredients for Active Skill slot " + std::to_string(slot) +
                            ": that slot has no skill in the build; import the skills first");
            continue;
        }
        build["skills"]["active"][slot - 1]["ingredients"] = names;
    }
    // The Base Trait slot's memory: the Hero tab's "Base" entry (it keeps it while a revival opens that slot).
    if (c.baseMemory.is_object()) {
        const auto had = std::find_if(memories.begin(), memories.end(),
                                      [](const nlohmann::json& m) { return m.value("slot", "") == "Base"; });
        if (had != memories.end()) memories.erase(had);
        if (c.baseMemory.contains("memory")) {
            const int type = c.baseMemory.value("type", 0), level = c.baseMemory.value("level", 0);
            nlohmann::json mem = c.baseMemory["memory"];
            mem.erase("revival");
            for (const char* key : {"fixed", "random"}) {
                nlohmann::json rows = nlohmann::json::array();
                for (const auto& row : mem[key])
                    if (row.contains("unknown"))
                        notes.push_back(std::string("Base Trait slot memory: set the ") + key + " affix with id " +
                                        std::to_string(row["unknown"].get<long long>()) + " by hand (not on tlidb)");
                    else
                        rows.push_back(row);
                mem[key] = rows;
            }
            memories.push_back({{"slot", "Base"}, {"name", memoryNames[type]}, {"lines", nlohmann::json::array()}, {"memory", mem},
                                {"trait_level_bonus", 1 + (level >= 30 ? 1 : 0) + (level >= 50 ? 1 : 0)}});
        }
    }
    return notes;
}

nlohmann::json importPacts(const std::string& text, const nlohmann::json& itemIds, const nlohmann::json& fates,
                           const nlohmann::json& servants, std::vector<std::string>& notes) {
    nlohmann::json out = nlohmann::json::array({nullptr, nullptr, nullptr});
    const std::vector<Node> dumps = parseDumps(text);
    const Node* page = findLast(dumps, "ContractInfosV2");
    if (!page) return out;
    static const nlohmann::json kNone = nlohmann::json::object();
    const nlohmann::json& fateTexts = itemIds.contains("fates") ? itemIds["fates"] : kNone;
    const nlohmann::json& names = servants.is_object() ? servants : kNone;
    // Levels: "ServantInfos" lists the account's Pactspirits with their star level; the level is the star level + 1
    // (owner, 2026-10-28: Elixir Fairies star 5 is level 6). Every dump counts, a later one first; the list is cut at
    // 30 entries like the others.
    std::map<std::string, int> stars;
    std::vector<const Node*> infos;
    for (const Node& d : dumps) findAll(d, "ServantInfos", infos);
    for (const Node* info : infos)
        if (const Node* list = info->get("servantData"))
            for (const Node& e : list->kids)
                if (!e.val("servantId").empty() && !e.val("starLevel").empty())
                    stars[e.val("servantId")] = static_cast<int>(toId(e.val("starLevel")));
    std::map<long long, std::size_t> areaSlot;   // area -> 0-2
    if (const Node* list = page->get("ContractDatas"))
        for (const Node& c : list->kids) {
            const long long area = toId(c.val("areaId")), servant = toId(c.val("servantId"));
            if (area < 1 || area > 3) continue;
            const std::string key = std::to_string(servant);
            if (!names.contains(key)) {
                notes.push_back("battle Pactspirit " + std::to_string(area) + ": game id " + key +
                                " is not in data/json/pactspirit_ids_owner.json; left as it is");
                continue;
            }
            out[static_cast<std::size_t>(area - 1)] = {{"name", names[key]}, {"fates", nlohmann::json::object()},
                                                         {"listed", nlohmann::json::array()}};
            if (stars.contains(key)) out[static_cast<std::size_t>(area - 1)]["level"] = std::clamp(stars[key] + 1, 1, 6);
            areaSlot[area] = static_cast<std::size_t>(area - 1);
        }
    const Node* points = page->get("pointDatas");
    if (!points) return out;
    // Point 11 is the Undetermined slot: an Undetermined Fate (item 350900) names the extra slots it opens in
    // "ExtraContractPoints" (CPT_MIDDLE Medium, CPT_SMALL Micro), and points 12-16 (tlidb's Destiny Slots) hold the
    // Fates in them, in that order (owner's log, 2026-10-28).
    std::map<std::size_t, std::vector<std::string>> extraKinds;            // pact -> the Undetermined Fate's slot kinds
    std::map<std::size_t, std::map<long long, nlohmann::json>> destiny;    // pact -> point -> Fate
    std::map<std::size_t, std::set<long long>> destinyListed;
    for (const Node& p : points->kids) {
        const long long id = toId(p.val("contractPointId")), area = id / 100, point = id % 100;
        if (!areaSlot.contains(area) || point < 1 || point > 16 || point == 10) continue;   // 10: the major node
        nlohmann::json& pact = out[areaSlot[area]];
        const Node* tattoo = p.get("tattoInfo");
        if (point == 11) {
            pact["undetermined_listed"] = true;
            std::vector<std::string>& kinds = extraKinds[areaSlot[area]];
            if (const Node* extra = tattoo ? tattoo->get("ExtraContractPoints") : nullptr)
                for (const Node& k : extra->kids) kinds.push_back(k.value);
            continue;
        }
        const std::string index = std::to_string(point - 1);
        if (point <= 9) pact["listed"].push_back(point - 1);
        else destinyListed[areaSlot[area]].insert(point);
        if (!tattoo) continue;
        const auto base = affixes(*tattoo, "BaseAffix");
        if (base.empty()) continue;
        std::vector<double> values = base[0].values;
        for (const Affix& m : affixes(p, "Modifiers"))
            if (m.id == base[0].id && !m.values.empty()) values = m.values;
        const std::string line = idText(fateTexts, base[0].id);
        // The Fate whose lines read as the logged one, of a kind this node takes (Micro on 1-6, the rest on 7-9).
        const nlohmann::json* fate = nullptr;
        for (const auto& f : fates) {
            std::string lines;
            for (const auto& l : f.value("lines", nlohmann::json::array())) lines += " " + l.get<std::string>();
            const bool micro = f.value("kind", "") == "Micro Fate";
            const bool microNode = point <= 9 ? point <= 6 : p.val("pointType") == "CPT_SMALL";
            if (!line.empty() && flat(lines) == flat(line) && micro == microNode) fate = &f;
        }
        if (!fate) {
            notes.push_back(pact.value("name", "") + ": Fate " + std::to_string(base[0].id) +
                            (line.empty() ? "" : " (\"" + line + "\")") + " on node " + std::to_string(point) + " left out");
            continue;
        }
        const nlohmann::json chosen = {{"name", fate->value("name", "")},
                                       {"values", ranges(line).empty() ? std::vector<double>{} : fit(values, line)}};
        if (point >= 12) destiny[areaSlot[area]][point] = chosen;
        else pact["fates"][index] = chosen;
    }
    // The Undetermined Fate as the Pactspirits tab keeps it: its variant ("2 Medium", "1 Medium + 2 Micro") and its
    // slots, Medium ones first.
    static const std::vector<std::pair<std::string, std::pair<int, int>>> kVariants = {
        {"1 Micro", {0, 1}},  {"2 Micro", {0, 2}},  {"3 Micro", {0, 3}},  {"4 Micro", {0, 4}},
        {"5 Micro", {0, 5}},  {"1 Medium", {1, 0}}, {"1 Medium + 1 Micro", {1, 1}},
        {"2 Medium", {2, 0}}, {"3 Medium", {3, 0}}, {"1 Medium + 2 Micro", {1, 2}}};
    for (std::size_t slot = 0; slot < out.size(); ++slot) {
        nlohmann::json& pact = out[slot];
        if (!pact.is_object() || !pact.value("undetermined_listed", false)) continue;
        pact.erase("undetermined_listed");
        const std::vector<std::string>& kinds = extraKinds[slot];
        if (kinds.empty()) {
            pact["undetermined"] = nlohmann::json::object();   // listed with no Undetermined Fate
            continue;
        }
        const int medium = static_cast<int>(std::count(kinds.begin(), kinds.end(), "CPT_MIDDLE"));
        const int micro = static_cast<int>(kinds.size()) - medium;
        std::string variant;
        for (const auto& [name, counts] : kVariants)
            if (counts == std::pair{medium, micro}) variant = name;
        if (variant.empty()) {
            notes.push_back(pact.value("name", "") + ": an Undetermined Fate with " + std::to_string(medium) + " Medium and " +
                            std::to_string(micro) + " Micro slots, which the Pactspirits tab does not have; left out");
            continue;
        }
        nlohmann::json extraSlots = nlohmann::json::array();
        for (const char* kind : {"CPT_MIDDLE", "CPT_SMALL"})
            for (std::size_t k = 0; k < kinds.size(); ++k)
                if (kinds[k] == kind) {
                    // A point the log did not list (cut at 30 entries) keeps the build's Fate in that slot.
                    const long long point = 12 + static_cast<long long>(k);
                    extraSlots.push_back(destiny[slot].contains(point)            ? destiny[slot][point]
                                    : destinyListed[slot].contains(point) ? nlohmann::json()
                                                                         : nlohmann::json{{"_keep", true}});
                }
        pact["undetermined"] = {{"variant", variant}, {"slots", extraSlots}};
    }
    if (cutOff(*points))
        notes.push_back("the game's log lists only 30 of the Pact page's nodes: Fates on the others are kept from the build; "
                        "check them on the Pactspirits tab");
    return out;
}

std::vector<std::string> applyPacts(nlohmann::json& build, const nlohmann::json& pacts) {
    std::vector<std::string> notes;
    nlohmann::json& list = build["pactspirits"];
    if (!list.is_array()) list = nlohmann::json::array();
    while (list.size() < 3) list.push_back({{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}});
    const nlohmann::json before = list;   // the build's own, matched by name: its order may differ from the page's
    for (std::size_t i = 0; i < 3 && i < pacts.size(); ++i) {
        if (!pacts[i].is_object()) continue;
        nlohmann::json old = nlohmann::json::object();
        for (const auto& b : before)
            if (b.value("kind", "") == "pact" && b.value("name", "") == pacts[i].value("name", "")) old = b;
        const bool same = !old.empty();
        const bool levelRead = pacts[i].contains("level");
        nlohmann::json entry = {{"name", pacts[i]["name"]}, {"kind", "pact"},
                                {"level", levelRead ? pacts[i]["level"].get<int>() : same ? old.value("level", 6) : 6},
                                {"fates", nlohmann::json::object()}};
        if (pacts[i].contains("undetermined")) {
            // From the log; a slot it did not list keeps the build's when the build has the same Undetermined Fate.
            nlohmann::json und = pacts[i]["undetermined"];
            const nlohmann::json oldUnd = same ? old.value("undetermined", nlohmann::json::object()) : nlohmann::json::object();
            const bool sameVariant = oldUnd.value("variant", "") == und.value("variant", "");
            const nlohmann::json oldSlots = oldUnd.value("slots", nlohmann::json::array());
            if (und.contains("slots"))
                for (std::size_t k = 0; k < und["slots"].size(); ++k)
                    if (und["slots"][k].is_object() && und["slots"][k].value("_keep", false))
                        und["slots"][k] = sameVariant && k < oldSlots.size() ? oldSlots[k] : nlohmann::json();
            if (!und.empty()) entry["undetermined"] = und;
        } else if (same && old.contains("undetermined")) {
            entry["undetermined"] = old["undetermined"];
        }
        std::set<long long> listed;
        for (const auto& x : pacts[i]["listed"]) listed.insert(x.get<long long>());
        const nlohmann::json oldFates = old.value("fates", nlohmann::json::object());
        if (same)
            for (const auto& [index, fate] : oldFates.items())
                if (!listed.contains(toId(index))) entry["fates"][index] = fate;
        for (const auto& [index, fate] : pacts[i]["fates"].items()) entry["fates"][index] = fate;
        if (!same && !levelRead)
            notes.push_back(pacts[i].value("name", "") + ": set its level (the log's Pactspirit list was cut before it; 6 for now)");
        list[i] = entry;
    }
    // A place the log did not fill takes the build's next Pactspirit the log did not name, so none appears twice.
    std::set<std::string> named;
    for (std::size_t i = 0; i < 3 && i < pacts.size(); ++i)
        if (pacts[i].is_object()) named.insert(pacts[i].value("name", ""));
    std::size_t next = 0;
    for (std::size_t i = 0; i < 3; ++i) {
        if (i < pacts.size() && pacts[i].is_object()) continue;
        while (next < before.size() && named.contains(before[next].value("name", "")) && !before[next].value("name", "").empty()) ++next;
        list[i] = next < before.size() ? before[next++] : nlohmann::json{{"name", ""}, {"kind", "custom"}, {"lines", nlohmann::json::array()}};
    }
    return notes;
}

namespace {

// A talent id's node on its board ("34070100": board 34, column 7, row 1, from 1); a god board's prefix is the god
// times 10. Null when the id names no node.
const nlohmann::json* talentNode(const nlohmann::json& boards, long long id, const nlohmann::json** board) {
    const long long prefix = id / 1000000, col = id / 10000 % 100 - 1, row = id / 100 % 100 - 1;
    *board = boardOf(boards, prefix % 10 == 0 ? prefix / 10 : prefix);
    if (!*board) return nullptr;
    for (const auto& n : (**board)["nodes"])
        if (n.value("col", -1LL) == col && n.value("row", -1LL) == row) return &n;
    return nullptr;
}

// A core talent id's name (column 0; the last four digits are its tier by required points and the option in it).
std::string coreName(const nlohmann::json& board, long long id) {
    std::vector<long long> tiers;
    for (const auto& c : board["core_talents"]) tiers.push_back(c.value("required_points", 0LL));
    std::sort(tiers.begin(), tiers.end());
    tiers.erase(std::unique(tiers.begin(), tiers.end()), tiers.end());
    const long long tier = id / 1000 % 10, option = id / 100 % 10;
    long long seen = 0;
    for (const auto& c : board["core_talents"])
        if (tier >= 1 && tier <= static_cast<long long>(tiers.size()) &&
            c.value("required_points", 0LL) == tiers[static_cast<std::size_t>(tier - 1)] && ++seen == option)
            return c.value("name", "");
    return "";
}

std::string joined(const nlohmann::json& mods) {
    std::string out;
    for (const auto& m : mods) out += (out.empty() ? "" : " | ") + m.get<std::string>();
    return out;
}

// The game's shapes as cells round the anchor, before turning, by ShapeId / 10: the last digit is not the shape (the
// owner's slate 260205 reshaped from S 1012 to T 1062, 2026-10-28), except for Residence of Stars, whose 2100 and 2101
// are mirror images (keyed by the whole id). From the owner's boards and the alpha tester's.
const std::map<long long, std::vector<std::pair<int, int>>>& gameShapes() {
    static const std::map<long long, std::vector<std::pair<int, int>>> k = {
        {101, {{0, 0}, {-1, 0}, {-1, -1}, {0, 1}}},   // an S (god slate)
        {102, {{0, 0}, {0, 1}, {1, 0}, {1, -1}}},     // the mirrored S
        {103, {{0, 0}, {1, 0}, {2, 0}, {0, -1}}},     // an L
        {104, {{0, 0}, {-1, 0}, {-2, 0}, {0, -1}}},   // the mirrored L
        {105, {{0, 0}, {1, 0}, {0, 1}, {1, 1}}},      // a Box
        {106, {{0, 0}, {-1, 0}, {1, 0}, {0, 1}}},     // a T
        {201, {{0, 0}}},                              // Sparks of Moth Fire, When Sparks Set the Prairie Ablaze
        {202, {{0, 0}, {0, -1}}},                     // Fallen Starlight
        {203, {{0, 0}, {1, 0}, {0, -1}}},             // A Corner of Divinity (unique 1005)
        {208, {{0, -3}, {0, -2}, {0, -1}, {0, 0}, {0, 1}, {0, 2}}},   // Space Rift (unique 1009), a whole column
        {2100, {{1, -2}, {1, -1}, {0, -1}, {-1, -1}, {2, 0}, {1, 0}, {0, 0}, {0, 1}}},    // Residence of Stars (unique 1011)
        {2101, {{-1, -2}, {-1, -1}, {0, -1}, {1, -1}, {-2, 0}, {-1, 0}, {0, 0}, {0, 1}}},  // its mirror image
        {209, {{-1, -1}, {-1, 0}, {0, -1}, {0, 0}, {0, 1}, {1, 0}, {1, 1}}},   // Pedigree of Gods
    };
    return k;
}

}  // namespace

nlohmann::json importSlates(const std::string& text, const nlohmann::json& boards, const nlohmann::json& itemIds,
                            const nlohmann::json& slates, const nlohmann::json& before, std::vector<std::string>& notes) {
    nlohmann::json out = nlohmann::json::array();
    // The board as the last dump that lists it has it.
    std::vector<const Node*> board;
    const std::vector<Node> dumps = parseDumps(text);   // the slates point into it
    for (const Node& d : dumps) {
        std::vector<const Node*> pages;
        findWithKey(d, "PageId", pages);
        std::vector<const Node*> here;
        for (const Node* p : pages)
            if (p->val("PageId") == "-4" && p->get("Item")) here.push_back(p);
        if (!here.empty()) board = here;
    }
    const nlohmann::json beforeList = before.is_array() ? before : nlohmann::json::array();
    // A talent's text as its board's slate pool writes it, which the Slates tab lists: a Legendary Medium talent ends
    // "(Max Active Divinity: 1)", a Hero Trait's "Source: ..." (owner's test board, 2026-10-28). The board's text when
    // the pool has none.
    auto slateText = [&](const std::string& board, const std::string& text) {
        static const nlohmann::json kNone = nlohmann::json::array();
        const nlohmann::json& pool = slates.contains("pools") && slates["pools"].contains(board) ? slates["pools"][board] : kNone;
        for (const auto& e : pool) {
            std::string bare = e.value("text", "");
            if (const std::size_t cut = std::min(bare.find("(Max Active Divinity"), bare.find("Source:")); cut != std::string::npos)
                bare.erase(cut);
            while (!bare.empty() && bare.back() == ' ') bare.pop_back();
            if (e.value("kind", "") != "core" && bare == text) return e.value("text", "");
        }
        if (!pool.empty()) notes.push_back(board + " talent \"" + text + "\" is not in its slate pool; check it in the Slates tab");
        return text;
    };
    // A talent id's mod as the Slates tab keeps it.
    auto mod = [&](long long id, std::string& where) -> nlohmann::json {
        const nlohmann::json* b = nullptr;
        const nlohmann::json* n = talentNode(boards, id, &b);
        if (!n) return nullptr;
        where = b->value("name", "");
        const long long type = n->value("type", 0LL);
        return {{"god", where}, {"kind", type == 4 ? "legendary" : type == 3 ? "medium" : "micro"},
                {"text", slateText(where, joined((*n)["mods"]))}, {"name", ""}};
    };
    for (const Node* p : board) {
        const Node& item = *p->get("Item");
        const long long index = toId(p->val("Index")), unique = toId(item.val("UniqueItmId")), shapeId = toId(item.val("ShapeId"));
        const int col = static_cast<int>(index / 10 - 1), row = static_cast<int>(index % 10 - 1);
        const int dir = static_cast<int>(toId(item.val("Direction")));
        std::vector<long long> talents, branded;
        if (const Node* list = item.get("BaseTalentList"))
            for (const Node& t : list->kids) talents.push_back(toId(t.value));
        if (const Node* list = item.get("talentSlotList"))
            for (const Node& t : list->kids)
                if (const long long id = toId(t.val("talentId"))) branded.push_back(id);
        const std::string where = "slate at column " + std::to_string(col + 1) + ", row " + std::to_string(row + 1);

        nlohmann::json slate;
        if (const long long nkBase = toId(item.val("BaseId")); nkBase >= 394004 && nkBase <= 394006) {
            // Nether King's Divinity (owner: the three skulls are one slate): its fixed talent and Brands are talent ids
            // on tlidb's Nether King's Divinity page (item_ids.json "slate_talents"), or a talent board's (the owner's
            // Contamination, 2026-10-28; lower rarities roll talent-board talents, rarer ones Nether King talents,
            // owner); the Source is the anchor cell. Its Divinity is its BaseId: 394004 Judgment, 394005
            // Contamination, 394006 Banishment (the owner's slates). A Banishment's InfluenceId 12000 + n is its
            // effect, n in tlidb's page order (the owner's 12009 is Tangle, confirmed 2026-10-28).
            static const nlohmann::json kNoTalents = nlohmann::json::object();
            const nlohmann::json& nkTexts = itemIds.contains("slate_talents") ? itemIds["slate_talents"] : kNoTalents;
            nlohmann::json fixed = nlohmann::json::array(), brands = nlohmann::json::array();
            std::string divinity = nkBase == 394005 ? "Contamination" : nkBase == 394006 ? "Banishment" : "Judgment";
            static const char* kBanishment[] = {"Demolisher", "Steep Strike", "Shadow Strike", "Spell Burst", "Ill Omen",
                                                "Quagmire", "Projection", "Provision", "Tangle", "Indomitable"};
            const long long effect = toId(item.val("InfluenceId")) - 12000;
            for (auto [ids, into] : {std::pair{&talents, &fixed}, std::pair{&branded, &brands}})
                for (long long id : *ids) {
                    std::string t = idText(nkTexts, id);
                    const nlohmann::json* b = nullptr;
                    if (const nlohmann::json* n = t.empty() ? talentNode(boards, id, &b) : nullptr)
                        t = slateText(b->value("name", ""), joined((*n)["mods"]));
                    if (t.empty()) {
                        notes.push_back("Nether King's Divinity: talent " + std::to_string(id) + " is not in item_ids.json; set it by hand");
                        into->push_back("");
                        continue;
                    }
                    into->push_back(t);
                }
            slate = {{"name", "Nether King's Divinity"}, {"kind", "netherking"}, {"slate", "Nether King's Divinity"},
                     {"shape", "Nether King"}, {"divinity", divinity}, {"cell", {col, row}}, {"rotation", 0},
                     {"fixed", fixed}, {"branded", brands}};
            if (divinity == "Banishment") {
                if (effect >= 1 && effect <= static_cast<long long>(std::size(kBanishment)))
                    slate["effect"] = kBanishment[effect - 1];
                else
                    notes.push_back("Nether King's Divinity: Banishment effect " + item.val("InfluenceId") + " is not known; set it by hand");
            }
            // Judgment and Banishment turn with the anchor cell their Source is on (quarter turns about the board
            // centre), as the Slates tab places them.
            const std::pair<int, int> anchor = divinity == "Banishment" ? std::pair{3, 5} : std::pair{1, 4};
            if (divinity != "Contamination")
                for (int t = 0; t < 4; ++t) {
                    std::pair<int, int> c = anchor;
                    for (int k = 0; k < t; ++k) c = {5 - c.second, c.first};
                    if (c == std::pair{col, row}) slate["rotation"] = t;
                }
            out.push_back(slate);
            continue;
        }
        const long long shapeKey = gameShapes().contains(shapeId) ? shapeId : shapeId / 10;
        if (!gameShapes().contains(shapeKey)) {
            notes.push_back(where + ": shape " + std::to_string(shapeId) + " is not known yet; add it by hand");
            continue;
        }
        // The cells it covers, and the Slates tab's shape, turn and flip covering the same.
        std::set<std::pair<int, int>> cells;
        for (auto [x, y] : gameShapes().at(shapeKey)) {
            for (int r = 0; r < dir % 4; ++r) std::tie(x, y) = std::pair{-y, x};
            cells.insert({col + x, row + y});
        }
        int minC = 99, minR = 99;
        for (const auto& [c, r] : cells) {
            minC = std::min(minC, c);
            minR = std::min(minR, r);
        }
        // Unique 1005 is A Corner of Divinity (owner, 2026-10-28).
        std::string type = unique == 1010 ? "Pedigree of Gods" : unique == 1003 ? "Fallen Starlight" : unique == 1005 ? "A Corner of Divinity"
                         : unique == 1001 ? "Sparks of Moth Fire" : unique == 1012 ? "When Sparks Set the Prairie Ablaze"
                         : unique == 1009 ? "Space Rift" : unique == 1011 ? "Residence of Stars" : "";
        const std::vector<std::string> candidates = !type.empty() ? std::vector<std::string>{type == "Sparks of Moth Fire" ||
                                                                       type == "When Sparks Set the Prairie Ablaze" ? "1x1" : type}
                                                                  : std::vector<std::string>{"L", "T", "Box", "S"};
        std::string shape;
        int rotation = 0;
        bool flip = false;
        for (const std::string& sh : candidates)
            for (int rot = 0; rot < 4 && shape.empty(); ++rot)
                for (bool f : {false, true}) {
                    const auto mine = SlateEditor::shapeCells(sh, rot, {minC, minR}, f);
                    if (shape.empty() && std::set<std::pair<int, int>>(mine.begin(), mine.end()) == cells) {
                        shape = sh;
                        rotation = rot;
                        flip = f;
                    }
                }
        if (shape.empty()) {
            notes.push_back(where + ": its shape does not match the Slates tab's; add it by hand");
            continue;
        }
        slate = {{"shape", shape}, {"rotation", rotation}, {"flip", flip}, {"cell", {minC, minR}}};
        if (type == "Sparks of Moth Fire" || type == "When Sparks Set the Prairie Ablaze") {
            // Sparks of Moth Fire's side is its InfluenceId, in the order tlidb's Sparks of Moth Fire page lists them
            // (owner, 2026-10-27): 1001 above, 1002 left, 1003 below, 1004 right (1001 and 1003 checked in the owner's
            // log, 1002 and 1004 confirmed by the owner on 2026-10-28); another keeps the build's side, else up. Unique
            // 1012 is When Sparks Set the Prairie Ablaze (owner).
            const nlohmann::json* old = nullptr;
            for (const auto& b : beforeList)
                if (b.value("slate", "") == type) old = &b;
            const long long influence = toId(item.val("InfluenceId"));
            const std::string logged = influence == 1001 ? "Up" : influence == 1002 ? "Left" : influence == 1003 ? "Down"
                                      : influence == 1004 ? "Right" : "";
            const std::string side = type != "Sparks of Moth Fire" ? "All"
                                     : !logged.empty()            ? logged
                                                                  : (old ? old->value("side", "Up") : "Up");
            slate.update({{"name", type}, {"kind", "sparks"}, {"slate", type}, {"side", side}});
            if (type == "Sparks of Moth Fire" && logged.empty())
                notes.push_back("Sparks of Moth Fire: its side (InfluenceId " + std::to_string(influence) + ") is not known yet; " +
                                (old ? "kept the build's" : "up for now") + ", check it");
        } else if (type == "Residence of Stars") {
            // Residence of Stars (unique 1011, the owner's test board, 2026-10-28) copies every touching slate.
            slate.update({{"name", type}, {"kind", "sparks"}, {"slate", type}, {"side", "Residence"}});
        } else if (type == "Space Rift") {
            // Space Rift (unique 1009) copies from the slate on one side: InfluenceId 7001 is left (owner's test board,
            // 2026-10-28) and 7002 right (ASSUMED: tlidb's Space Rift page lists left then right, and Sparks of Moth
            // Fire's ids follow its page's order); another keeps the build's side, else left, with a note.
            const nlohmann::json* old = nullptr;
            for (const auto& b : beforeList)
                if (b.value("slate", "") == type) old = &b;
            const long long influence = toId(item.val("InfluenceId"));
            const std::string logged = influence == 7001 ? "RiftLeft" : influence == 7002 ? "RiftRight" : "";
            slate.update({{"name", type}, {"kind", "sparks"}, {"slate", type},
                          {"side", !logged.empty() ? logged : old ? old->value("side", "RiftLeft") : "RiftLeft"}});
            if (logged.empty())
                notes.push_back("Space Rift: its side (InfluenceId " + std::to_string(influence) + ") is not known yet; " +
                                (old ? "kept the build's" : "left for now") + ", check it");
        } else if (!type.empty()) {
            // Pedigree of Gods, Fallen Starlight or A Corner of Divinity: mods from talent ids, core talents by name.
            nlohmann::json mods = nlohmann::json::array(), cores = nlohmann::json::array();
            for (long long id : talents) {
                std::string god;
                if (nlohmann::json m = mod(id, god); m.is_object()) {
                    mods.push_back(m);
                    continue;
                }
                const nlohmann::json* b = nullptr;
                talentNode(boards, id, &b);
                const std::string core = b ? coreName(*b, id) : "";
                if (!core.empty()) cores.push_back(core);
                else notes.push_back(type + ": talent " + std::to_string(id) + " left out");
            }
            const std::string level = item.val("Level");
            slate.update({{"name", type == "Fallen Starlight" ? type + " (Lv" + level + ")" : type}, {"kind", "legendary"},
                          {"slate", type}, {"side", ""}, {"mods", mods}});
            if (!cores.empty()) {
                slate["core_count"] = cores.size();
                slate["core_talents"] = cores;
            }
            nlohmann::json lines = nlohmann::json::array();
            for (const auto& m : mods)
                for (const QString& l : QString::fromStdString(m.value("text", "")).split(" | ")) lines.push_back(l.toStdString());
            slate["lines"] = lines;
        } else {
            // A god slate: its god from its talents' boards, 2 fixed talents and up to 3 branded. A legacy slate (an
            // older version of the game: six-digit talent ids, the owner's Lv 90 God of Machines slate, 2026-10-28) is
            // left out (owner).
            if (std::any_of(talents.begin(), talents.end(), [](long long id) { return id > 0 && id < 10000000; }))
                continue;
            nlohmann::json fixed = nlohmann::json::array(), brandedText = nlohmann::json::array();
            std::string god;
            for (auto [ids, into] : {std::pair{&talents, &fixed}, std::pair{&branded, &brandedText}})
                for (long long id : *ids) {
                    const nlohmann::json* b = nullptr;
                    const nlohmann::json* n = talentNode(boards, id, &b);
                    if (!n) {
                        notes.push_back(where + ": talent " + std::to_string(id) + " left out");
                        continue;
                    }
                    into->push_back(slateText(b->value("name", ""), joined((*n)["mods"])));
                    if (god.empty())
                        if (const nlohmann::json* g = boardOf(boards, id / 10000000)) god = g->value("name", "");
                }
            const std::string label = shape == "Box" ? "2x2" : shape == "S" ? (flip ? "Z" : "S") : shape;
            slate.update({{"name", god + "'s Divinity (" + label + ")"}, {"kind", "god"}, {"god", god}, {"fixed", fixed},
                          {"branded", brandedText}});
            nlohmann::json lines = nlohmann::json::array();
            for (const char* key : {"fixed", "branded"})
                for (const auto& t : slate[key])
                    for (const QString& l : QString::fromStdString(t.get<std::string>()).split(" | ")) lines.push_back(l.toStdString());
            slate["lines"] = lines;
        }
        out.push_back(slate);
    }
    return out;
}

}  // namespace gamelog
