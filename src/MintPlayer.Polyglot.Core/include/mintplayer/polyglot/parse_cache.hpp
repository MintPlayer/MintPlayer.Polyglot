#pragma once

#include <cstddef>
#include <string>
#include <unordered_set>

#include "mintplayer/polyglot/ast.hpp"
#include "mintplayer/polyglot/diagnostics.hpp"

// P42 R8 (D16): the per-process parse cache. A build of an 800-module library compiles one closure per root and per
// target, and every closure used to lex and parse each module it reaches again. A module's parse depends on its text
// alone, apart from the file id stamped into every position, which the compile assigns. So the cache keeps one
// pristine parse per module, keyed by its canonical path (a std module by its logical name, the entry by its path),
// and serves a copy with the file id rewritten. The text is compared on every lookup: a changed module (watch mode,
// the language server, a test that edits a resolver) misses and replaces its entry, so a stale parse is never served.
//
// Only a parse that reported nothing is kept, and only a parse with a real file id (> 0): a hit replays no
// diagnostics, and the id-0 callers (format, importSpecifiers) parse text that belongs to no compile. Thread-safe.

namespace mintplayer::polyglot {

// Lex and parse `source` into `out`, through the cache. Returns false when lexing or parsing reported an error (the
// errors are in `diags`, as an uncached parse leaves them).
bool parseCached(const std::string& key, const std::string& source, int fileId, DiagnosticBag& diags,
                 CompilationUnit& out);

struct ParseCacheStats {
    std::size_t hits = 0;
    std::size_t misses = 0;
    std::size_t entries = 0;
};
ParseCacheStats parseCacheStats();
void clearParseCache(); // drops every entry and zeroes the counters
// P43 slice 13 (#86, D14(a)): a long-lived process (the language server) bounds the cache. `evictParseCache` drops
// one entry (a deleted or closed file); true when one was there. `pruneParseCache` keeps only the entries whose key
// is in `live` (the modules some open document's closure still reaches) and returns how many it dropped.
bool evictParseCache(const std::string& key);
std::size_t pruneParseCache(const std::unordered_set<std::string>& live);

} // namespace mintplayer::polyglot
