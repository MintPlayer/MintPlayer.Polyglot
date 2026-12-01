#pragma once
// P43 D15 (issue #86): declaration keys — module-scoped names by identity.
//
// Every user declaration of a module-level name (a type, a union case, a module value) takes as its internal name a
// KEY: its source name, then \x01, the declaring file id in decimal, then \xFF ("Shape\x013\xFF"). Every reference to
// it carries the same key — TypeRefs, Name expressions, patterns, import lists, every table of sema, lowering and the
// emitter — so two same-named declarations of different modules differ by construction: no lookup can conflate them,
// and a missed spot fails loudly (a bare source name finds nothing). Std, core and builtins keep bare names.
//
// Why these bytes: \x01 sorts below every printable character, so any order keyed by name ("Shape" < "Shapes") is
// unchanged by the key; \xFF never occurs in valid UTF-8, so `\x01<digits>\xFF` cannot occur in a source identifier
// or in any string value the lexer accepts, which makes stripping exact (`strip`) — even inside a string literal.
// Keys leave the compiler only through `strip`: finished output, diagnostics and the language server's model.

#include <string>

namespace mintplayer::polyglot::declkey {

constexpr char kOpen = '\x01';
constexpr char kClose = '\xFF';

inline std::string make(const std::string& name, int fileId) {
    return name + kOpen + std::to_string(fileId) + kClose;
}

// The length of the key infix starting at `i` (`\x01<digits>\xFF`), or 0 when none starts there.
inline std::size_t infixAt(const std::string& s, std::size_t i) {
    if (i >= s.size() || s[i] != kOpen) return 0;
    std::size_t j = i + 1;
    while (j < s.size() && s[j] >= '0' && s[j] <= '9') ++j;
    if (j == i + 1 || j >= s.size() || s[j] != kClose) return 0;
    return j + 1 - i;
}

inline bool has(const std::string& s) {
    for (std::size_t i = s.find(kOpen); i != std::string::npos; i = s.find(kOpen, i + 1))
        if (infixAt(s, i)) return true;
    return false;
}

// `s` with every key infix removed: the source spelling.
inline std::string strip(const std::string& s) {
    std::size_t i = s.find(kOpen);
    if (i == std::string::npos) return s;
    std::string out;
    out.reserve(s.size());
    std::size_t from = 0;
    for (; i != std::string::npos; i = s.find(kOpen, i + 1)) {
        const std::size_t n = infixAt(s, i);
        if (!n) continue;
        out.append(s, from, i - from);
        from = i + n;
        i = from - 1;
    }
    out.append(s, from, std::string::npos);
    return out;
}

// The declaring file id of a key `name\x01<id>\xFF` (exactly one infix, at the end), or 0 for a bare name.
inline int fileOf(const std::string& s) {
    const std::size_t i = s.rfind(kOpen);
    if (i == std::string::npos || infixAt(s, i) != s.size() - i) return 0;
    return std::stoi(s.substr(i + 1, s.size() - i - 2));
}

// Is `s` exactly one key (not a bare name, not a composite)?
inline bool isKey(const std::string& s) { return fileOf(s) != 0 && !has(s.substr(0, s.rfind(kOpen))); }

// `s` without the key infix it ENDS with (any infix inside it stays): `i32.twice\x013\xFF` -> `i32.twice`.
inline std::string dropTrailing(const std::string& s) {
    const std::size_t i = s.rfind(kOpen);
    if (i == std::string::npos || infixAt(s, i) != s.size() - i) return s;
    return s.substr(0, i);
}

} // namespace mintplayer::polyglot::declkey
