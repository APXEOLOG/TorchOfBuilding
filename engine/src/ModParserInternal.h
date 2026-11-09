#pragma once

// The mod parser's own pieces, shared by its files; tob/ModParser.h is its interface. The files, by what they hold:
//   ModParser.cpp              parseModLine and its cache, parseModText, canonicalVar / canonicalFlag, shared helpers
//   ModParserRaw.cpp           parseRawLine(): lines read whole as written, before preprocess()
//   ModParserPreprocess.cpp    preprocess(): wording made uniform before any matching
//   ModParserLine.cpp          parseUncached(): whole-line rules, conditions and per clauses, then rules() on each part
//   ModParserRules*.cpp        rules(), in three parts: Offence, Defence, Ailments (the broadest damage lines last)
//   ModParserWhole*.cpp        wholeLineRules(), in four parts: Blessings, Heroes, Minions, Gear
// Every table is tried in order and the first rule that matches wins, so each part keeps its place (ModParserLine.cpp
// puts the parts together). ParserRegex.h: the patterns and their literal prefilter.

#include "tob/ModParser.h"

#include "ParserRegex.h"

#include <functional>
#include <optional>
#include <regex>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

// Keeps a function out of its caller: MSVC's optimizer is superlinear in a function's size (CLAUDE.md, "Compile time"),
// and a part called once would otherwise be inlined back into the whole.
#ifndef TOB_NOINLINE
#if defined(_MSC_VER)
#define TOB_NOINLINE __declspec(noinline)
#else
#define TOB_NOINLINE __attribute__((noinline))
#endif
#endif

namespace tob::parser {

// In-game Shotgun Effect tooltip: "Most skills' subsequent on hit damage is 36%", unless the skill states its own.
inline constexpr double kDefaultShotgunFalloff = 64.0;

// The Config switch for fights that are not against an Elite. The calculator assumes the dummy, an Elite, so lines
// "against Elites" or "when an Elite is nearby" count unless it is set (owner).
inline const std::string kNotElite = "not fighting an elite";
// Nearby is within 6 m of the target, Proximity within 4 m (owner, 2026-10-28). The calculator assumes the player stands
// that close to the dummy unless these Config switches say otherwise; out of Nearby is also out of Proximity.
inline const std::string kNotNearby = "not nearby the enemy";
inline const std::string kNotInProximity = "not in proximity of the enemy";

inline constexpr const char* kNum = R"(([+-]?\d+(?:\.\d+)?))";
inline constexpr const char* kQual = R"(((?:[a-z]+ )*))";   // zero or more qualifier words, each followed by a space

std::string trim(std::string s);
bool contains(const std::string& s, std::string_view part);
// Removes every occurrence of `part`; returns true if anything was removed.
bool strip(std::string& s, std::string_view part);
bool stripPrefix(std::string& s, std::string_view prefix);
// Applies qualifier words such as "attack", "spell", "fire", "elemental", "hit" to a mod.
bool applyQualifiers(const std::string& words, Mod& mod, std::string& error);

struct Rule {
    Re pattern;
    // Fills `mods` from the match; returns false with `error` set if the match is unusable.
    std::function<bool(const std::smatch&, std::vector<Mod>&, std::string&)> build;
};

Mod make(std::string stat, ModType type, double value);
// Rule for "<num>% [additional] <qualifiers> <stat words>" style lines.
Rule qualifiedRule(const std::string& suffix, std::string stat, ModType type, bool percent = true);
std::string capitalised(std::string s);

// Exact (normalized) lines that set a flag stat.
const std::unordered_map<std::string, std::string>& flagLines();

// The rules tried on each part of a line (ModParserLine.cpp), and their parts in the order they are tried.
const std::vector<Rule>& rules();
void addOffenceRules(std::vector<Rule>& r);   // ModParserRulesOffence.cpp
void addDefenceRules(std::vector<Rule>& r);   // ModParserRulesDefence.cpp
void addAilmentRules(std::vector<Rule>& r);   // ModParserRulesAilments.cpp

// Whole lines matched before the condition and per clauses are taken off (ModParserLine.cpp), and their parts in order.
const std::vector<Rule>& wholeLineRules();
void addBlessingLineRules(std::vector<Rule>& r);   // ModParserWholeBlessings.cpp
void addHeroLineRules(std::vector<Rule>& r);       // ModParserWholeHeroes.cpp
void addMinionLineRules(std::vector<Rule>& r);     // ModParserWholeMinions.cpp
void addGearLineRules(std::vector<Rule>& r);       // ModParserWholeGear.cpp

// Rewrites that make wording uniform before any matching (ModParserPreprocess.cpp).
std::string preprocess(std::string_view line, ParseResult& result);
// Lines read whole as written, before preprocess() (ModParserRaw.cpp): the result, or nothing when `line` is none of them.
// `result` is the caller's, with its line set.
std::optional<ParseResult> parseRawLine(std::string_view line, const std::string& source, ParseResult& result);
// One line, not cached (ModParserLine.cpp).
ParseResult parseUncached(std::string_view line, const std::string& source);

// Empties parseModLine's cache (tests that must parse lines afresh).
void clearParseCache();

} // namespace tob::parser
