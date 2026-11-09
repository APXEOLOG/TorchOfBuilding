#include "ParserRegex.h"

#include <algorithm>
#include <atomic>
#include <cstring>
#include <mutex>
#include <utility>

namespace tob::parser {

namespace {

using Op = Prefilter::Op;

// Thrown inside the analysis for anything it does not read with certainty; the pattern then gets no check.
struct Unsupported {};

bool containsText(std::string_view s, std::string_view t) {
    if (t.empty()) return true;
    if (t.size() > s.size()) return false;
    const char* p = s.data();
    const char* const last = s.data() + (s.size() - t.size());   // the last place a match can start
    while (p <= last) {
        const void* hit = std::memchr(p, t[0], static_cast<std::size_t>(last - p) + 1);
        if (!hit) return false;
        p = static_cast<const char*>(hit);
        if (std::memcmp(p + 1, t.data() + 1, t.size() - 1) == 0) return true;
        ++p;
    }
    return false;
}

// One element of an alternative: a character, a group (its disjunction in `body`), anything else that consumes text
// (".", a class, "\d", a backreference), an anchor, a word boundary, a lookahead "(?=...)" (its disjunction in `body`)
// or a negative one "(?!...)". `min` is the quantifier's lower bound when `quantified`.
struct Term {
    enum class Kind : std::uint8_t { Char, Group, Other, Bol, Eol, Boundary, Look, NotLook };
    Kind kind = Kind::Other;
    char c = 0;
    std::string_view body;
    bool quantified = false;
    std::size_t min = 1;
};

// p[i] is '['; the index after its ']'. "[]", "[^]" (grammars disagree on them) and "[" inside a class ("[:alpha:]")
// are not read.
std::size_t skipClass(std::string_view p, std::size_t i) {
    std::size_t j = i + 1;
    if (j < p.size() && p[j] == '^') ++j;
    if (j < p.size() && p[j] == ']') throw Unsupported{};
    for (; j < p.size(); ++j) {
        if (p[j] == '\\') {
            if (++j >= p.size()) throw Unsupported{};
            continue;
        }
        if (p[j] == '[') throw Unsupported{};
        if (p[j] == ']') return j + 1;
    }
    throw Unsupported{};
}

// p[i] is '('; the index after its ')'.
std::size_t skipGroup(std::string_view p, std::size_t i) {
    int depth = 0;
    for (std::size_t j = i; j < p.size(); ++j) {
        const char c = p[j];
        if (c == '\\') {
            if (++j >= p.size()) throw Unsupported{};
            continue;
        }
        if (c == '[') {
            j = skipClass(p, j) - 1;
            continue;
        }
        if (c == '(') ++depth;
        else if (c == ')' && --depth == 0) return j + 1;
    }
    throw Unsupported{};
}

// The alternatives of a disjunction, split at its own '|' (not those inside groups or classes).
std::vector<std::string_view> alternatives(std::string_view body) {
    std::vector<std::string_view> out;
    std::size_t start = 0;
    for (std::size_t j = 0; j < body.size(); ++j) {
        const char c = body[j];
        if (c == '\\') {
            if (++j >= body.size()) throw Unsupported{};
            continue;
        }
        if (c == '[') {
            j = skipClass(body, j) - 1;
            continue;
        }
        if (c == '(') {
            j = skipGroup(body, j) - 1;
            continue;
        }
        if (c == ')') throw Unsupported{};
        if (c == '|') {
            out.push_back(body.substr(start, j - start));
            start = j + 1;
        }
    }
    out.push_back(body.substr(start));
    return out;
}

// "\X" that stands for the character X itself. Letters and digits other than the known escapes are not read.
bool literalEscape(char e) {
    return e != '\0' && std::strchr("^$\\.*+?()[]{}|/-'%:,;\"#&!=<>~@ ", e) != nullptr;
}

bool quantifierStart(char c) { return c == '*' || c == '+' || c == '?' || c == '{'; }

std::vector<Term> termsOf(std::string_view alt) {
    std::vector<Term> out;
    for (std::size_t j = 0; j < alt.size();) {
        Term t;
        const char c = alt[j];
        switch (c) {
        case '^':
            t.kind = Term::Kind::Bol;
            ++j;
            break;
        case '$':
            t.kind = Term::Kind::Eol;
            ++j;
            break;
        case '.':
            t.kind = Term::Kind::Other;
            ++j;
            break;
        case '[':
            t.kind = Term::Kind::Other;
            j = skipClass(alt, j);
            break;
        case '(': {
            const std::size_t end = skipGroup(alt, j);
            const std::string_view inner = alt.substr(j + 1, end - j - 2);
            if (inner.starts_with("?:")) {
                t.kind = Term::Kind::Group;
                t.body = inner.substr(2);
            } else if (inner.starts_with("?=")) {
                t.kind = Term::Kind::Look;
                t.body = inner.substr(2);
            } else if (inner.starts_with("?!")) {
                t.kind = Term::Kind::NotLook;
            } else if (inner.starts_with("?")) {
                throw Unsupported{};
            } else {
                t.kind = Term::Kind::Group;
                t.body = inner;
            }
            j = end;
            break;
        }
        case '\\': {
            if (j + 1 >= alt.size()) throw Unsupported{};
            const char e = alt[j + 1];
            j += 2;
            if (e == 'b' || e == 'B') {
                t.kind = Term::Kind::Boundary;
            } else if (e != '\0' && std::strchr("dDwWsSnrtfv", e)) {
                t.kind = Term::Kind::Other;
            } else if (e >= '0' && e <= '9') {   // a backreference (or \0)
                t.kind = Term::Kind::Other;
                while (j < alt.size() && alt[j] >= '0' && alt[j] <= '9') ++j;
            } else if (literalEscape(e)) {
                t.kind = Term::Kind::Char;
                t.c = e;
            } else {
                throw Unsupported{};
            }
            break;
        }
        case ')':
        case '|':
        case '*':
        case '+':
        case '?':
        case '{':
        case '}':
        case ']':
            throw Unsupported{};
        default:
            t.kind = Term::Kind::Char;
            t.c = c;
            ++j;
            break;
        }
        if (j < alt.size() && quantifierStart(alt[j])) {
            if (t.kind == Term::Kind::Bol || t.kind == Term::Kind::Eol || t.kind == Term::Kind::Boundary ||
                t.kind == Term::Kind::Look || t.kind == Term::Kind::NotLook)
                throw Unsupported{};
            std::size_t min = 0;
            if (alt[j] == '+') {
                min = 1;
                ++j;
            } else if (alt[j] == '*' || alt[j] == '?') {
                ++j;
            } else {   // {n}, {n,}, {n,m}
                std::size_t k = j + 1, digits = 0;
                for (; k < alt.size() && alt[k] >= '0' && alt[k] <= '9'; ++k, ++digits) min = min * 10 + static_cast<std::size_t>(alt[k] - '0');
                if (digits == 0 || digits > 6) throw Unsupported{};
                if (k < alt.size() && alt[k] == ',') {
                    ++k;
                    while (k < alt.size() && alt[k] >= '0' && alt[k] <= '9') ++k;
                }
                if (k >= alt.size() || alt[k] != '}') throw Unsupported{};
                j = k + 1;
            }
            if (j < alt.size() && alt[j] == '?') ++j;   // lazy
            if (j < alt.size() && quantifierStart(alt[j])) throw Unsupported{};
            t.quantified = true;
            t.min = min;
        }
        out.push_back(t);
    }
    return out;
}

Prefilter leaf(Op op, std::string text) {
    Prefilter p;
    p.op = op;
    p.text = std::move(text);
    return p;
}

Prefilter disjunction(std::string_view body, bool atStart, bool atEnd);

// One alternative. atStart / atEnd: it begins at the start / ends at the end of the text (a whole-string match, or
// "^" / "$" around it); its own "^" and "$" set them too.
Prefilter alternative(std::string_view alt, bool atStart, bool atEnd) {
    const std::vector<Term> t = termsOf(alt);
    std::size_t b = 0, e = t.size();
    if (b < e && t[b].kind == Term::Kind::Bol) {
        atStart = true;
        ++b;
    }
    if (e > b && t[e - 1].kind == Term::Kind::Eol) {
        atEnd = true;
        --e;
    }
    Prefilter all;
    all.op = Op::And;
    std::string run;
    std::size_t runStart = 0;
    // A run of plain characters: it is in every match; at the start or end of the alternative, it starts or ends it.
    const auto close = [&](bool reachesEnd) {
        if (run.empty()) return;
        all.parts.push_back(leaf(Op::Contains, run));
        if (atStart && runStart == b) all.parts.push_back(leaf(Op::StartsWith, run));
        if (atEnd && reachesEnd) all.parts.push_back(leaf(Op::EndsWith, run));
        run.clear();
    };
    for (std::size_t k = b; k < e; ++k) {
        const Term& term = t[k];
        switch (term.kind) {
        case Term::Kind::Bol:
        case Term::Kind::Eol:
            throw Unsupported{};   // an anchor inside the alternative
        case Term::Kind::Char:
            if (run.empty()) runStart = k;
            if (!term.quantified) {
                run += term.c;
            } else if (term.min >= 1) {   // "x+": one x for sure, then maybe more
                run += term.c;
                close(false);
            } else {   // "x?", "x*": not for sure
                close(false);
            }
            break;
        case Term::Kind::Group:
            close(false);
            if (!term.quantified) all.parts.push_back(disjunction(term.body, atStart && k == b, atEnd && k + 1 == e));
            else if (term.min >= 1) all.parts.push_back(disjunction(term.body, false, false));
            break;
        case Term::Kind::Look:   // "(?=X)": X matches here, so its texts are in the string; it need not reach the end
            close(false);
            all.parts.push_back(disjunction(term.body, atStart && k == b, false));
            break;
        case Term::Kind::Other:
        case Term::Kind::Boundary:
        case Term::Kind::NotLook:
            close(false);
            break;
        }
    }
    close(true);
    return all;
}

Prefilter disjunction(std::string_view body, bool atStart, bool atEnd) {
    const std::vector<std::string_view> alts = alternatives(body);
    if (alts.size() == 1) return alternative(alts[0], atStart, atEnd);
    Prefilter any;
    any.op = Op::Or;
    for (const std::string_view a : alts) any.parts.push_back(alternative(a, atStart, atEnd));
    return any;
}

bool isLeaf(const Prefilter& p) { return p.op == Op::Contains || p.op == Op::StartsWith || p.op == Op::EndsWith; }

int rank(const Prefilter& p) {
    switch (p.op) {
    case Op::StartsWith: return 0;
    case Op::EndsWith: return 1;
    case Op::Contains: return 2;
    default: return 3;
    }
}

Prefilter simplify(Prefilter p) {
    if (p.op != Op::And && p.op != Op::Or) {
        if (isLeaf(p) && p.text.empty()) return {};
        return p;
    }
    std::vector<Prefilter> parts;
    for (Prefilter& q : p.parts) {
        Prefilter s = simplify(std::move(q));
        if (s.op == Op::True) {
            if (p.op == Op::Or) return {};   // one alternative with no condition: the Or says nothing
            continue;
        }
        if (s.op == p.op) {
            for (Prefilter& r : s.parts) parts.push_back(std::move(r));
        } else {
            parts.push_back(std::move(s));
        }
    }
    if (p.op == Op::And) {
        // A Contains that another text of the And holds already (or an earlier equal Contains) adds nothing.
        std::vector<Prefilter> kept;
        for (std::size_t i = 0; i < parts.size(); ++i) {
            const Prefilter& a = parts[i];
            bool implied = false;
            for (std::size_t k = 0; a.op == Op::Contains && k < parts.size() && !implied; ++k) {
                const Prefilter& o = parts[k];
                if (k == i || !isLeaf(o) || o.text.find(a.text) == std::string::npos) continue;
                implied = o.op != Op::Contains || o.text.size() > a.text.size() || k < i;
            }
            if (!implied) kept.push_back(a);
        }
        parts = std::move(kept);
        // Cheap and telling checks first: the ends, then the longest texts, then the any-of groups.
        std::stable_sort(parts.begin(), parts.end(), [](const Prefilter& x, const Prefilter& y) {
            if (rank(x) != rank(y)) return rank(x) < rank(y);
            return rank(x) == 2 && x.text.size() > y.text.size();
        });
    }
    if (parts.empty()) return {};
    if (parts.size() == 1) return std::move(parts.front());
    Prefilter out;
    out.op = p.op;
    out.parts = std::move(parts);
    return out;
}

std::atomic<bool> gCheck{false};
std::atomic<std::size_t> gMisses{0};
std::mutex gMissMutex;
std::vector<std::string> gMissReports;

// A match the prefilter would have skipped (check mode only).
void noteMiss(const std::string& pattern, const std::string& s) {
    ++gMisses;
    std::lock_guard lock(gMissMutex);
    if (gMissReports.size() < 20) gMissReports.push_back("'" + pattern + "' on '" + s + "'");
}

} // namespace

bool Prefilter::test(std::string_view s) const {
    switch (op) {
    case Op::True:
        return true;
    case Op::Contains:
        return containsText(s, text);
    case Op::StartsWith:
        return s.size() >= text.size() && std::memcmp(s.data(), text.data(), text.size()) == 0;
    case Op::EndsWith:
        return s.size() >= text.size() && std::memcmp(s.data() + (s.size() - text.size()), text.data(), text.size()) == 0;
    case Op::And:
        for (const Prefilter& p : parts)
            if (!p.test(s)) return false;
        return true;
    case Op::Or:
        for (const Prefilter& p : parts)
            if (p.test(s)) return true;
        return false;
    }
    return true;
}

std::string Prefilter::describe() const {
    switch (op) {
    case Op::True: return "true";
    case Op::Contains: return "contains(" + text + ")";
    case Op::StartsWith: return "starts(" + text + ")";
    case Op::EndsWith: return "ends(" + text + ")";
    case Op::And:
    case Op::Or: {
        std::string out;
        for (const Prefilter& p : parts) {
            if (!out.empty()) out += op == Op::And ? " & " : " | ";
            out += p.op == Op::And || p.op == Op::Or ? "(" + p.describe() + ")" : p.describe();
        }
        return out;
    }
    }
    return "true";
}

Prefilter analysePattern(std::string_view pattern, bool fullMatch) {
    try {
        return simplify(disjunction(pattern, fullMatch, fullMatch));
    } catch (const Unsupported&) {
        return {};
    }
}

Re::Re(std::string pattern)
    : pattern_(std::move(pattern)),
      regex_(pattern_, std::regex::ECMAScript | std::regex::optimize),
      full_(analysePattern(pattern_, true)),
      partial_(analysePattern(pattern_, false)) {}

bool Re::match(const std::string& s) const {
    if (full_.test(s)) return std::regex_match(s, regex_);
    if (gCheck.load(std::memory_order_relaxed) && std::regex_match(s, regex_)) {
        noteMiss(pattern_, s);
        return true;
    }
    return false;
}

bool Re::match(const std::string& s, std::smatch& m) const {
    if (full_.test(s)) return std::regex_match(s, m, regex_);
    if (gCheck.load(std::memory_order_relaxed) && std::regex_match(s, m, regex_)) {
        noteMiss(pattern_, s);
        return true;
    }
    if (!m.empty()) m = std::smatch();   // as a failed std::regex_match leaves it (no reset when it already is)
    return false;
}

bool Re::search(const std::string& s) const {
    if (partial_.test(s)) return std::regex_search(s, regex_);
    if (gCheck.load(std::memory_order_relaxed) && std::regex_search(s, regex_)) {
        noteMiss(pattern_, s);
        return true;
    }
    return false;
}

bool Re::search(const std::string& s, std::smatch& m) const {
    if (partial_.test(s)) return std::regex_search(s, m, regex_);
    if (gCheck.load(std::memory_order_relaxed) && std::regex_search(s, m, regex_)) {
        noteMiss(pattern_, s);
        return true;
    }
    if (!m.empty()) m = std::smatch();   // as a failed std::regex_search leaves it (no reset when it already is)
    return false;
}

std::string Re::replace(const std::string& s, const std::string& format) const {
    // No match: std::regex_replace copies the text as it is.
    if (partial_.test(s)) return std::regex_replace(s, regex_, format);
    if (gCheck.load(std::memory_order_relaxed) && std::regex_search(s, regex_)) {
        noteMiss(pattern_, s);
        return std::regex_replace(s, regex_, format);
    }
    return s;
}

void setPrefilterCheck(bool on) { gCheck.store(on); }

std::size_t prefilterMisses() { return gMisses.load(); }

std::vector<std::string> prefilterMissReports() {
    std::lock_guard lock(gMissMutex);
    return gMissReports;
}

} // namespace tob::parser
