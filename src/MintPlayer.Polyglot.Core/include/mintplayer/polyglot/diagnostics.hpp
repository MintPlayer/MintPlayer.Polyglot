#pragma once

#include <functional>
#include <set>
#include <string>
#include <utility>
#include <vector>

#include "mintplayer/polyglot/declkey.hpp"

// Source positions and the diagnostic bag shared by every pass. A diagnostic carries a 1-based
// line/column and a human-readable message; the bag accumulates them so a pass can report many
// errors before giving up (real recovery arrives in P3).

namespace mintplayer::polyglot {

struct SourcePos {
    int line = 1;
    int col = 1;
    int fileId = 0;   // index into the compilation's source-file table (0 = the primary/only file). Rides by
                      // value through every token/AST/IR position, so multi-file positions cost no plumbing (§4.8).
};

enum class Severity { Error, Warning, Info, Hint };

struct Diagnostic {
    SourcePos pos;                        // start (1-based)
    SourcePos end;                        // end (1-based, exclusive); == pos when the reporter gave only a point
    std::string message;
    Severity severity = Severity::Error;
};

class DiagnosticBag {
public:
    // Point diagnostics (the common case): the range is a single position; a consumer that has the source
    // (e.g. the language server) widens it to the identifier at that spot. The overload takes an explicit end.
    // P43 D15: a message that names a declaration names it by its key (declkey.hpp); the reader sees the source name.
    void error(SourcePos pos, std::string message) {
        if (ignored(pos, true)) return;
        items_.push_back({pos, pos, declkey::strip(message), Severity::Error});
    }
    void error(SourcePos pos, SourcePos end, std::string message) {
        if (ignored(pos, true)) return;
        items_.push_back({pos, end, declkey::strip(message), Severity::Error});
    }
    void warn(SourcePos pos, std::string message) {
        if (ignored(pos, false)) return;
        items_.push_back({pos, pos, declkey::strip(message), Severity::Warning});
    }

    // `hasErrors` counts only error-severity items, so a future warning never blocks compilation.
    bool hasErrors() const {
        for (const auto& d : items_) if (d.severity == Severity::Error) return true;
        return false;
    }
    const std::vector<Diagnostic>& items() const { return items_; }

    // P47 D8 (issue #129): what is wrong inside a body of another library is not this project's to fix, and its code is
    // not generated here. `foreign` tells which files are a library's; sema says when it is inside a body.
    void setForeignFiles(std::function<bool(int fileId)> foreign) { foreign_ = std::move(foreign); }
    void setInBody(bool inBody) { inBody_ = inBody; }
    const std::set<int>& filesWithIgnoredErrors() const { return ignoredIn_; }

private:
    bool ignored(SourcePos pos, bool isError) {
        if (!inBody_ || !foreign_ || !foreign_(pos.fileId)) return false;
        if (isError) ignoredIn_.insert(pos.fileId);
        return true;
    }
    std::function<bool(int)> foreign_;
    bool inBody_ = false;
    std::set<int> ignoredIn_;
    std::vector<Diagnostic> items_;
};

} // namespace mintplayer::polyglot
