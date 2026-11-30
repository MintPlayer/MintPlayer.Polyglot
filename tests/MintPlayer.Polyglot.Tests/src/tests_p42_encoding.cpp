// P42 (issue #83) slice 3: what the compiler and the generated tables promise about std.encoding's MODULES
// (docs/prd/issue-83-dwg-library/PLAN.md §T: T2.11, T2.12, T2.14 and T9.3's encoding chain). The encodings'
// behaviour is the conformance suite's (tests/conformance/programs/encoding_*.pg, goldens from native .NET 10).

#include "test_support.hpp"

#include "mintplayer/polyglot/std_generated.hpp"

#include <algorithm>
#include <string>
#include <vector>

namespace {

std::size_t pageFiles(const EmitResult& r, std::string* names = nullptr) {
    std::size_t n = 0;
    for (const auto& m : r.modules) {
        if (m.basename.rfind("__polyglot_std_encoding_cp", 0) == 0) {
            ++n;
            if (names) *names += " " + m.basename;
        }
    }
    return n;
}

// The module's import lines, in order.
std::vector<std::string> importLines(const std::string& source) {
    std::vector<std::string> out;
    std::size_t at = 0;
    while (at < source.size()) {
        std::size_t nl = source.find('\n', at);
        if (nl == std::string::npos) nl = source.size();
        const std::string line = source.substr(at, nl - at);
        if (line.rfind("import ", 0) == 0) out.push_back(line);
        at = nl + 1;
    }
    return out;
}

} // namespace

void run_p42_encoding() {
    // ---- T2.11: a page is opt-in. std.encoding alone emits no table; one page import emits exactly that page ----
    {
        EmitResult r = compile("import { Encoding } from \"std.encoding\"\n"
                               "fn roundTrip(s: string): string => Encoding.utf8().decode(Encoding.utf8().encode(s))\n",
                               findTarget("typescript"), nullptr, LibConfig{}, "main.pg");
        std::string names;
        check(r.ok && pageFiles(r, &names) == 0 && has(moduleCode(r, "__polyglot_std_encoding"), "export class Encoding") &&
                  !has(allCode(r), "_pg_fromTable(932"),
              "P42 T2.11: a program importing only std.encoding emits no page table (pages:" + names + ")");
    }
    {
        EmitResult r = compile("import { cp932 } from \"std.encoding.cp932\"\nfn page(): i32 => cp932().codePage\n",
                               findTarget("typescript"), nullptr, LibConfig{}, "main.pg");
        std::string names;
        const std::string page = moduleCode(r, "__polyglot_std_encoding_cp932");
        check(r.ok && pageFiles(r, &names) == 1 && has(page, "_pg_fromTable(932, \"") &&
                  has(r.code, "from \"./__polyglot_std_encoding_cp932\""),
              "P42 T2.11: importing std.encoding.cp932 emits exactly that page, as its own file (pages:" + names + ")");
        // T9.3 (slice 3): a std module importing another std module imports its file — the page names Encoding
        // from the one shared __polyglot_std_encoding file and carries no copy of the class.
        check(has(page, "from \"./__polyglot_std_encoding\"") && !has(page, "class Encoding") &&
                  has(moduleCode(r, "__polyglot_std_encoding"), "export class Encoding"),
              "P42 T9.3: the TS page file imports Encoding from __polyglot_std_encoding");
    }
    {
        const char* prog = "import { cp932 } from \"std.encoding.cp932\"\nfn page(): i32 => cp932().codePage\n";
        EmitResult py = compile(prog, findTarget("python"), nullptr, LibConfig{}, "main.pg");
        check(py.ok && has(moduleCode(py, "__polyglot_std_encoding_cp932"), "from .__polyglot_std_encoding import"),
              "P42 T9.3: the Python page file imports from __polyglot_std_encoding");
        EmitResult php = compile(prog, findTarget("php"), nullptr, LibConfig{}, "main.pg");
        check(php.ok && has(moduleCode(php, "__polyglot_std_encoding_cp932"),
                            "require_once __DIR__ . '/__polyglot_std_encoding.php';"),
              "P42 T9.3: the PHP page file requires __polyglot_std_encoding.php");
    }

    // ---- T2.12: every generated module resolves through the std registry; the tables name their .NET ----
    {
        const std::string net = kEncodingTablesNetVersion;
        check(net == "10.0", "P42 T2.12: the tables were generated from .NET 10.0 (D23), not " + net);
        std::size_t pages = 0;
        std::string unresolved, unnamed;
        for (const GeneratedStdModule* g = kGeneratedStdModules; g->path; ++g) {
            const std::string path = g->path;
            const std::string tail = path.substr(path.rfind('.') + 1);
            const bool isPage = tail.rfind("cp", 0) == 0;
            pages += isPage ? 1 : 0;
            const std::string prog = isPage
                ? "import { " + tail + " } from \"" + path + "\"\nfn page(): i32 => " + tail + "().codePage\n"
                : "import { codePage } from \"" + path + "\"\nfn page(): bool => codePage(1252) != null\n";
            EmitResult r = compile(prog, findTarget("csharp"));
            if (!r.ok) unresolved += " " + path;
            if (isPage && !has(g->source, "the tables .NET " + net + " uses (generated)")) unnamed += " " + path;
        }
        check(pages == 42 && unresolved.empty(),
              "P42 T2.12: all 42 pages and the dispatcher compile through the std registry (failed:" + unresolved + ")");
        check(unnamed.empty(), "P42 T2.12: every page module's header names the .NET version (missing:" + unnamed + ")");
    }

    // ---- T2.14: a page imports std.encoding and nothing else; the dispatcher imports every page ----
    {
        std::string bad;
        std::vector<std::string> pagePaths;
        const char* dispatcher = nullptr;
        for (const GeneratedStdModule* g = kGeneratedStdModules; g->path; ++g) {
            const std::string path = g->path;
            if (path == "std.encoding.codepages") {
                dispatcher = g->source;
                continue;
            }
            pagePaths.push_back(path);
            const auto imps = importLines(g->source);
            if (imps.size() != 1 || imps[0] != "import { Encoding } from \"std.encoding\"") bad += " " + path;
        }
        check(bad.empty(), "P42 T2.14: every page imports exactly std.encoding's Encoding (offenders:" + bad + ")");
        std::string missing;
        const auto imps = dispatcher ? importLines(dispatcher) : std::vector<std::string>{};
        for (const auto& p : pagePaths) {
            const std::string want = "import { " + p.substr(p.rfind('.') + 1) + " } from \"" + p + "\"";
            if (std::find(imps.begin(), imps.end(), want) == imps.end()) missing += " " + p;
        }
        check(dispatcher && imps.size() == pagePaths.size() + 1 && missing.empty(),
              "P42 T2.14: std.encoding.codepages imports all 42 pages and Encoding (missing:" + missing + ")");
    }
}
