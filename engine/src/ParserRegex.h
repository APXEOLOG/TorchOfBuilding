#pragma once

// std::regex with a literal prefilter, for the mod parser (engine/src only).
//
// Each pattern is analysed once, when it is built, for text every match must have: a literal run outside groups and
// quantifiers, a run the string must start with (right after "^", or the first thing of a whole-string match) or end
// with (right before "$", or the last thing), and any-of groups for alternations. match(), search() and replace() check
// that text with plain string compares before they run the regex; when it is missing the regex cannot match, so it is
// not run. The answer is always the regex's own: the check only skips calls that would fail, and a pattern the analysis
// does not understand gets no check. std::regex is slow (Debug most of all), and most of the parser's ~950 patterns
// fail on any one line.

#include <cstddef>
#include <cstdint>
#include <regex>
#include <string>
#include <string_view>
#include <vector>

namespace tob::parser {

// A necessary condition for a match, as a small and/or tree of string checks on the text the regex runs on.
struct Prefilter {
    enum class Op : std::uint8_t { True, Contains, StartsWith, EndsWith, And, Or };
    Op op = Op::True;
    std::string text;              // Contains / StartsWith / EndsWith
    std::vector<Prefilter> parts;  // And / Or

    bool test(std::string_view s) const;
    // "starts(abc) & (contains(x) | contains(y))", for tests and reports.
    std::string describe() const;
};

// The condition for `pattern` (ECMAScript, the parser's grammar) to match: the whole string (fullMatch, as
// std::regex_match) or anywhere in it (std::regex_search, std::regex_replace). Op::True when it cannot tell.
Prefilter analysePattern(std::string_view pattern, bool fullMatch);

class Re {
public:
    // Built as the parser always built its patterns: ECMAScript | optimize.
    explicit Re(std::string pattern);

    bool match(const std::string& s) const;
    bool match(const std::string& s, std::smatch& m) const;
    bool search(const std::string& s) const;
    bool search(const std::string& s, std::smatch& m) const;
    std::string replace(const std::string& s, const std::string& format) const;

    // Whether the regex may match `s` (false: it cannot).
    bool mayMatch(std::string_view s) const { return full_.test(s); }
    bool maySearch(std::string_view s) const { return partial_.test(s); }

    const std::regex& regex() const { return regex_; }
    const std::string& pattern() const { return pattern_; }
    const Prefilter& matchFilter() const { return full_; }
    const Prefilter& searchFilter() const { return partial_; }

private:
    std::string pattern_;
    std::regex regex_;
    Prefilter full_;
    Prefilter partial_;
};

inline Re re(const std::string& pattern) { return Re(pattern); }

// The std::regex_match / regex_search / regex_replace calls for an Re, with the same arguments in the same order. On a
// skipped call `m` is left as a failed std::regex_match leaves it: empty, size() 0.
inline bool rxMatch(const std::string& s, std::smatch& m, const Re& r) { return r.match(s, m); }
inline bool rxMatch(const std::string& s, const Re& r) { return r.match(s); }
inline bool rxSearch(const std::string& s, std::smatch& m, const Re& r) { return r.search(s, m); }
inline bool rxSearch(const std::string& s, const Re& r) { return r.search(s); }
inline std::string rxReplace(const std::string& s, const Re& r, const std::string& format) { return r.replace(s, format); }
// As std::regex_match / regex_search: no match results into a temporary string.
bool rxMatch(const std::string&&, std::smatch&, const Re&) = delete;
bool rxSearch(const std::string&&, std::smatch&, const Re&) = delete;

// Soundness check for the tests: while on, every call the prefilter would skip runs the regex as well, and a match it
// would have skipped is counted, the first 20 reported with their pattern and text (the regex's answer is returned).
// Off by default.
void setPrefilterCheck(bool on);
std::size_t prefilterMisses();
std::vector<std::string> prefilterMissReports();

} // namespace tob::parser
