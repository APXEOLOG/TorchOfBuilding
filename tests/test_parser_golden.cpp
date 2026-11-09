// Parser golden check: every line the builds in data/builds and the tests hand to parseModLine, with the parser's whole
// result for it (tests/parser_golden.jsonl, one JSON object per line, sorted by line). Any change to any field of any
// result fails here: ok, the error, inert and the other flags, and every Mod's stat, type, value, tags, group,
// conditions, per clause, scope, effect and buff timings.
//
// First pinned on 2026-11-09 from the parser as it stood before the literal prefilter and the split into several files,
// so it holds that refactor to "not one result changed". When a parse change is meant, re-pin:
//   tob_tests "[.pin-parser-golden]"
// (TOB_PARSER_GOLDEN_ADD=<file> adds lines: a JSON array of strings, or one line per row.) The diff of the .jsonl
// shows which lines the change touched. TOB_PARSER_GOLDEN_FILE=<file> checks or pins another golden file instead (a
// larger local corpus, such as every line tob_coverage reads from data/json).
//
// Also here: the parser's literal prefilter (engine/src/ParserRegex.h), which skips regexes that cannot match.

#include "tob/ModParser.h"

#include "../engine/src/ModParserInternal.h"
#include "../engine/src/ParserRegex.h"

#include <catch2/catch_test_macros.hpp>
#include <nlohmann/json.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <fstream>
#include <regex>
#include <set>
#include <sstream>
#include <string>
#include <vector>

using namespace tob;

namespace {

std::string env(const char* name) {
#ifdef _MSC_VER
    char* value = nullptr;
    std::size_t size = 0;
    if (_dupenv_s(&value, &size, name) != 0 || !value) return {};
    std::string out(value);
    std::free(value);
    return out;
#else
    const char* value = std::getenv(name);
    return value ? value : "";
#endif
}

const std::string kGoldenFile = [] {
    const std::string file = env("TOB_PARSER_GOLDEN_FILE");
    return !file.empty() ? file : std::string(TOB_DATA_DIR) + "/../tests/parser_golden.jsonl";
}();

nlohmann::json number(double v) {
    if (std::isfinite(v)) return v;
    return std::isnan(v) ? "nan" : v > 0 ? "inf" : "-inf";
}

nlohmann::json toJson(const Mod& m) {
    nlohmann::json j = nlohmann::json::object();
    j["stat"] = m.stat;
    j["type"] = std::string(toString(m.type));
    j["value"] = number(m.value);
    if (m.requiredTags) j["requiredTags"] = m.requiredTags;
    if (m.anyTags) j["anyTags"] = m.anyTags;
    if (m.damageTypes) j["damageTypes"] = m.damageTypes;
    if (!m.group.empty()) j["group"] = m.group;
    if (!m.conditions.empty()) {
        nlohmann::json conditions = nlohmann::json::array();
        for (const Condition& c : m.conditions)
            conditions.push_back({{"flag", c.flag}, {"negate", c.negate}, {"var", c.var}, {"atLeast", number(c.atLeast)}});
        j["conditions"] = conditions;
    }
    if (m.per) {
        const PerStat& p = *m.per;
        nlohmann::json per = {{"var", p.var}, {"per", number(p.per)}, {"multiplies", p.multiplies}, {"exact", p.exact}};
        if (p.limit) per["limit"] = number(*p.limit);
        if (p.maxStacks) per["maxStacks"] = number(*p.maxStacks);
        if (p.maxSteps) per["maxSteps"] = number(*p.maxSteps);
        j["per"] = per;
    }
    if (!m.skillScope.empty()) j["skillScope"] = m.skillScope;
    if (!m.effectStat.empty()) j["effectStat"] = m.effectStat;
    if (!m.effectScope.empty()) j["effectScope"] = m.effectScope;
    if (m.critBuffSeconds != 0.0) j["critBuffSeconds"] = number(m.critBuffSeconds);
    if (m.critBuffInterval != 0.0) j["critBuffInterval"] = number(m.critBuffInterval);
    if (m.castBuffSeconds != 0.0) j["castBuffSeconds"] = number(m.castBuffSeconds);
    if (m.timedSeconds != 0.0) j["timedSeconds"] = number(m.timedSeconds);
    if (m.timedCooldown != 0.0) j["timedCooldown"] = number(m.timedCooldown);
    if (!m.source.empty()) j["source"] = m.source;
    return j;
}

// The whole result for `in`, defaults left out (both sides are written by this function, so a field that differs or is
// set on one side only makes the objects unequal).
nlohmann::json toJson(const std::string& in, const ParseResult& r) {
    nlohmann::json j = nlohmann::json::object();
    j["in"] = in;
    if (r.line != in) j["line"] = r.line;
    j["ok"] = r.ok;
    if (r.inert) j["inert"] = true;
    if (r.multiplies) j["multiplies"] = true;
    if (r.supportScoped) j["supportScoped"] = true;
    if (r.selfScoped) j["selfScoped"] = true;
    if (r.playerBuff) j["playerBuff"] = true;
    if (!r.effectStat.empty()) j["effectStat"] = r.effectStat;
    if (r.fixedEffect) j["fixedEffect"] = true;
    if (r.critBuffSeconds != 0.0) j["critBuffSeconds"] = number(r.critBuffSeconds);
    if (r.castBuffSeconds != 0.0) j["castBuffSeconds"] = number(r.castBuffSeconds);
    if (r.interval != 0.0) j["interval"] = number(r.interval);
    if (!r.error.empty()) j["error"] = r.error;
    if (!r.mods.empty()) {
        nlohmann::json mods = nlohmann::json::array();
        for (const Mod& m : r.mods) mods.push_back(toJson(m));
        j["mods"] = mods;
    }
    return j;
}

std::vector<nlohmann::json> readGolden() {
    std::vector<nlohmann::json> records;
    std::ifstream in(kGoldenFile, std::ios::binary);
    for (std::string row; std::getline(in, row);) {
        if (!row.empty() && row.back() == '\r') row.pop_back();
        if (!row.empty()) records.push_back(nlohmann::json::parse(row));
    }
    return records;
}

// Shard `shard` of `shards` (ctest runs each TEST_CASE in its own process, so the shards run side by side).
void checkGolden(std::size_t shard, std::size_t shards) {
    const std::vector<nlohmann::json> golden = readGolden();
    REQUIRE(golden.size() > 1000);
    std::size_t checked = 0, changed = 0;
    std::ostringstream report;
    for (std::size_t i = shard; i < golden.size(); i += shards) {
        const nlohmann::json& want = golden[i];
        const std::string in = want.at("in").get<std::string>();
        const nlohmann::json got = toJson(in, parseModLine(in));
        ++checked;
        if (got == want) continue;
        if (++changed <= 20) report << "\n  was: " << want.dump() << "\n  now: " << got.dump() << "\n";
    }
    INFO(changed << " of " << checked << " results changed (tests/parser_golden.jsonl; re-pin with tob_tests "
                    "\"[.pin-parser-golden]\" only when the change is meant):" << report.str());
    CHECK(changed == 0);
}

// The prefilter's soundness on the golden lines, shard `shard` of `shards`: with the check on, every regex call the
// prefilter would skip runs as well, and a match it would have skipped is reported. Release parses every line, Debug
// every 16th (std::regex is slow there, and the skipped calls run).
void checkPrefilter(std::size_t shard, std::size_t shards) {
    const std::vector<nlohmann::json> golden = readGolden();
    REQUIRE(golden.size() > 1000);
#ifdef NDEBUG
    const std::size_t step = 1;
#else
    const std::size_t step = 16;
#endif
    struct CheckOn {   // lines parsed afresh with the check on; off again however the test ends
        CheckOn() {
            parser::clearParseCache();
            parser::setPrefilterCheck(true);
        }
        ~CheckOn() {
            parser::setPrefilterCheck(false);
            parser::clearParseCache();
        }
    } on;
    const std::size_t before = parser::prefilterMisses();
    std::size_t checked = 0;
    for (std::size_t i = shard * step; i < golden.size(); i += shards * step) {
        parseModLine(golden[i].at("in").get<std::string>());
        ++checked;
    }
    const std::size_t misses = parser::prefilterMisses() - before;
    std::ostringstream report;
    for (const std::string& miss : parser::prefilterMissReports()) report << "\n  " << miss;
    INFO(misses << " regex matches in " << checked
                << " lines that the prefilter would have skipped (engine/src/ParserRegex.cpp):" << report.str());
    CHECK(misses == 0);
}

} // namespace

TEST_CASE("Parser golden 1/4", "[parser][golden]") { checkGolden(0, 4); }
TEST_CASE("Parser golden 2/4", "[parser][golden]") { checkGolden(1, 4); }
TEST_CASE("Parser golden 3/4", "[parser][golden]") { checkGolden(2, 4); }
TEST_CASE("Parser golden 4/4", "[parser][golden]") { checkGolden(3, 4); }

TEST_CASE("Prefilter skips no match on the golden lines 1/4", "[parser][prefilter]") { checkPrefilter(0, 4); }
TEST_CASE("Prefilter skips no match on the golden lines 2/4", "[parser][prefilter]") { checkPrefilter(1, 4); }
TEST_CASE("Prefilter skips no match on the golden lines 3/4", "[parser][prefilter]") { checkPrefilter(2, 4); }
TEST_CASE("Prefilter skips no match on the golden lines 4/4", "[parser][prefilter]") { checkPrefilter(3, 4); }

// What the analysis reads from a pattern: texts at the start or end, texts anywhere, any-of groups; "true" (no check)
// for whatever it does not read.
TEST_CASE("Prefilter: the texts every match must have", "[parser][prefilter]") {
    using parser::analysePattern;
    const auto full = [](const char* pattern) { return analysePattern(pattern, true).describe(); };
    const auto partial = [](const char* pattern) { return analysePattern(pattern, false).describe(); };
    CHECK(full(R"(^foo (\d+) bar$)") == "starts(foo ) & ends( bar)");
    CHECK(partial(R"(foo (\d+) bar)") == "contains(foo ) & contains( bar)");
    CHECK(partial(R"(^foo)") == "starts(foo)");
    CHECK(partial(R"(bar$)") == "ends(bar)");
    CHECK(partial(R"(\bfoo\b)") == "contains(foo)");
    // A whole-string match starts and ends with its first and last texts, alternatives each their own.
    CHECK(full(R"((?:abc|de)f)") == "ends(f) & (starts(abc) | starts(de))");
    CHECK(full(R"(^a\.b\(c\)$)") == "starts(a.b(c)) & ends(a.b(c))");
    // Optional and repeated parts: "a?" is not sure, "(?:ab)+" has "ab" somewhere.
    CHECK(full(R"(^a?bc$)") == "ends(bc)");
    CHECK(full(R"(^x(?:ab)+y$)") == "starts(x) & ends(y) & contains(ab)");
    CHECK(full(R"(x*)") == "true");
    // An empty alternative says nothing; a lookahead's texts are in the string.
    CHECK(full(R"(^(?:a|)b$)") == "ends(b)");
    CHECK(full(R"(^(?=.*foo).*$)") == "contains(foo)");
    CHECK(full(R"(^(?!foo)bar$)") == "ends(bar)");
    // Not read: no check.
    CHECK(full(R"((?<=x)y)") == "true");
    CHECK(full(R"(\x41b)") == "true");
    CHECK(full(R"([]a]b)") == "true");
}

// Every pattern against every text: a match is never skipped, and Re answers as std::regex does (a skipped match call
// leaves its results empty, as a failed std::regex_match does).
TEST_CASE("Prefilter: Re answers as std::regex", "[parser][prefilter]") {
    const std::vector<std::string> patterns = {
        R"(^\+?(\d+)% additional (fire|cold) damage$)",
        R"(^(.*) for (\w+) and (\w+) skills$)",
        R"(^(?:a|ab)(?:c|bcd)(?:d*)$)",
        R"(x+y?z)",
        R"(^(?=.*\bfoo\b)(?!.*bar).*$)",
        R"((?:ab)+c|d)",
        R"(a\.b|a-b)",
        R"(^(?:)x$)",
        R"(\d+ ?m(?: nearby)?)",
        R"(^when (?:you|allies) (?:hit|are hit), (.+)$)",
        "–",
        R"(^[+-]?[\d.]+% (?:additional )?damage(?: for this skill)?\.?$)",
        R"(^(.*?)(?:(?:,|\.)? (?:stacking|stacks)|,) up to (\d+) times?$)",
        R"( for combo (starter \d|starter|finisher)\b)",
        R"((stacking|stacks) up to)",
    };
    const std::vector<std::string> texts = {
        "+10% additional fire damage", "5% additional cold damage", "10% additional lightning damage",
        "+8% damage for attack and spell skills", "abcd", "abbcd", "acd", "abc", "xz", "xxyz", "yz", "foo baz",
        "a foo b", "foo bar", "food", "ababc", "d", "abd", "a.b", "a-b", "axb", "x", "", "10 m", "10m nearby",
        "when you hit, +5% damage", "when allies are hit, x", "5–10", "+12.5% additional damage for this skill.",
        "12% damage", "+3% damage, stacking up to 5 times", "+3% damage. stacks up to 1 time", "+3% damage, up to 2 times",
        "+5% damage for combo starter 2 when x", "+5% damage for combo finisher", "stacks up to",
    };
    const std::string earlierText = "x";
    const std::regex earlierRegex("x");
    for (const std::string& pattern : patterns) {
        const parser::Re r(pattern);
        const std::regex plain(pattern, std::regex::ECMAScript | std::regex::optimize);
        for (const std::string& text : texts) {
            INFO("pattern '" << pattern << "', text '" << text << "'");
            const bool matches = std::regex_match(text, plain), found = std::regex_search(text, plain);
            if (matches) CHECK(r.mayMatch(text));
            if (found) CHECK(r.maySearch(text));
            CHECK(r.match(text) == matches);
            CHECK(r.search(text) == found);
            CHECK(r.replace(text, "<$&>") == std::regex_replace(text, plain, "<$&>"));
            std::smatch m;
            std::regex_match(earlierText, m, earlierRegex);   // a result left from an earlier call
            CHECK(r.match(text, m) == matches);
            CHECK(m.size() == (matches ? plain.mark_count() + 1 : 0));
            std::regex_match(earlierText, m, earlierRegex);
            CHECK(r.search(text, m) == found);
            CHECK(m.size() == (found ? plain.mark_count() + 1 : 0));
        }
    }
}

// The analysis reads nearly every pattern of the rule tables, so the parser stays fast (Debug most of all).
TEST_CASE("Prefilter: the rule tables are read", "[parser][prefilter]") {
    std::size_t rules = 0, unread = 0;
    std::ostringstream report;
    for (const std::vector<parser::Rule>* table : {&parser::rules(), &parser::wholeLineRules()})
        for (const parser::Rule& rule : *table) {
            ++rules;
            if (rule.pattern.matchFilter().op != parser::Prefilter::Op::True) continue;
            if (++unread <= 20) report << "\n  " << rule.pattern.pattern();
        }
    INFO(unread << " of " << rules << " patterns get no check:" << report.str());
    CHECK(unread * 50 <= rules);   // at most 2%
}

// Rewrites tests/parser_golden.jsonl from the parser as it is now: the lines already in it, plus any in the file named by
// TOB_PARSER_GOLDEN_ADD. Hidden: run only by name, when a parse change is meant.
TEST_CASE("Pin parser golden", "[.pin-parser-golden]") {
    std::set<std::string> lines;
    for (const nlohmann::json& record : readGolden()) lines.insert(record.at("in").get<std::string>());
    if (const std::string add = env("TOB_PARSER_GOLDEN_ADD"); !add.empty()) {
        std::ifstream in(add, std::ios::binary);
        REQUIRE(in);
        const std::string text((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
        const std::size_t first = text.find_first_not_of(" \t\r\n");
        if (first != std::string::npos && text[first] == '[') {
            for (const nlohmann::json& line : nlohmann::json::parse(text)) lines.insert(line.get<std::string>());
        } else {
            std::istringstream rows(text);
            for (std::string row; std::getline(rows, row);) {
                if (!row.empty() && row.back() == '\r') row.pop_back();
                if (!row.empty()) lines.insert(row);
            }
        }
    }
    // An empty line is not a mod line (parseModText skips them).
    std::erase_if(lines, [](const std::string& line) { return normalizeText(line).empty(); });
    std::ofstream out(kGoldenFile, std::ios::binary | std::ios::trunc);
    REQUIRE(out);
    for (const std::string& line : lines) out << toJson(line, parseModLine(line)).dump() << "\n";
    REQUIRE(out.good());
    WARN(lines.size() << " lines pinned in " << kGoldenFile);
}
