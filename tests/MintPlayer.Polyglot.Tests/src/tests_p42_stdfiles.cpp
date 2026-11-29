// P42 (issue #83) slice 1b, D21: on a target where every file carries its own prelude (manifest
// `preludePerFile`: TS, Python, PHP), each non-core std module with emitted declarations is written ONCE, as
// the shared file `__polyglot_std_<module>` beside the entry, and every file that uses it imports it. std.core
// stays copied per file; C# keeps std in the entry (or the shared prelude). The parts of T9.2/T9.3
// (docs/prd/issue-83-dwg-library/PLAN.md §T) that std.io and std.strings reach today; the encoding chain and
// BinaryReader parts arrive with slices 2/3.

#include "test_support.hpp"

namespace {

const ModuleFile* stdFile(const EmitResult& r, const std::string& basename) {
    for (const auto& m : r.modules)
        if (m.basename == basename) return &m;
    return nullptr;
}

std::size_t stdFileCount(const EmitResult& r) {
    std::size_t n = 0;
    for (const auto& m : r.modules) n += m.stdModule ? 1 : 0;
    return n;
}

} // namespace

void run_p42_stdfiles() {
    // Two user files that both reach std.strings: one shared file, imported by both, defined by neither.
    const char* modA = "import \"std.strings\"\nfn firstOf(s: string): string => s.charAt(0)\n";
    const char* entry = "import \"std.strings\"\nimport { firstOf } from \"./a\"\n"
                        "fn pair(s: string): string => s.charAt(1) + firstOf(s)\n";

    // ---- T9.2: TS writes std.strings once and links it from every file that uses it ----
    {
        MapModuleResolver res({{"./a", modA}});
        EmitResult r = compile(entry, findTarget("typescript"), &res, LibConfig{}, "main.pg");
        const ModuleFile* sf = stdFile(r, "__polyglot_std_strings");
        check(r.ok && sf && sf->stdModule && sf->sourcePath == "std.strings" && stdFileCount(r) == 1,
              "P42 D21: TS emits std.strings once, as the std module file __polyglot_std_strings");
        check(sf && has(sf->code, "export function _pg_charAt(self: string, index: number): string"),
              "P42 D21: the std file defines (and exports) the charAt guard");
        const std::string a = moduleCode(r, "a");
        const std::string imp = "import { _pg_charAt } from \"./__polyglot_std_strings\"";
        check(has(r.code, imp) && has(a, imp), "P42 D21: the entry and the user module both import the guard");
        check(!has(r.code, "function _pg_charAt") && !has(a, "function _pg_charAt"),
              "P42 D21: neither user file carries its own copy of the guard");
    }

    // ---- T9.3: the shared file's bytes never depend on the root that wrote it ----
    // Root A reaches only charAt, root B only substring: the file holds the whole module either way, so two
    // roots writing into one directory dedupe instead of conflicting.
    {
        const char* rootA = "import \"std.strings\"\nfn f(s: string): string => s.charAt(0)\n";
        const char* rootB = "import \"std.strings\"\nfn g(s: string): string => s.substring(0, 1)\n";
        for (const char* t : {"typescript", "python", "php"}) {
            EmitResult a = compile(rootA, findTarget(t), nullptr, LibConfig{}, "a.pg");
            EmitResult b = compile(rootB, findTarget(t), nullptr, LibConfig{}, "b.pg");
            const std::string sa = moduleCode(a, "__polyglot_std_strings"), sb = moduleCode(b, "__polyglot_std_strings");
            check(a.ok && b.ok && !sa.empty() && sa == sb,
                  std::string("P42 D21: two roots reaching different std.strings functions write identical bytes on ") + t);
        }
    }

    // ---- Python imports the guard by name; PHP requires the file and guards its functions ----
    {
        MapModuleResolver res({{"./a", modA}});
        EmitResult py = compile(entry, findTarget("python"), &res, LibConfig{}, "main.pg");
        check(py.ok && has(py.code, "from __polyglot_std_strings import _pg_charAt") &&
                  has(moduleCode(py, "a"), "from __polyglot_std_strings import _pg_charAt") &&
                  has(moduleCode(py, "__polyglot_std_strings"), "def _pg_charAt"),
              "P42 D21: Python files import the guard from the std module file");
        EmitResult php = compile(entry, findTarget("php"), &res, LibConfig{}, "main.pg");
        const std::string phpStd = moduleCode(php, "__polyglot_std_strings");
        check(php.ok && has(php.code, "require_once __DIR__ . '/__polyglot_std_strings.php';") &&
                  has(moduleCode(php, "a"), "require_once __DIR__ . '/__polyglot_std_strings.php';"),
              "P42 D21: PHP files require the std module file");
        // Copies in two output directories can both be loaded into one PHP process: a guard keeps the second
        // definition from being a fatal redeclaration.
        check(has(phpStd, "function_exists(") && !has(php.code, "function _pg_charAt"),
              "P42 D21: PHP guards the std module's functions with function_exists");
    }

    // ---- C# is not a per-file-prelude target: std stays in the entry, no std module file ----
    {
        MapModuleResolver res({{"./a", modA}});
        EmitResult cs = compile(entry, findTarget("csharp"), &res, LibConfig{}, "main.pg");
        bool noStdFile = cs.ok;
        for (const auto& m : cs.modules) noStdFile = noStdFile && !m.stdModule && !has(m.basename, "__polyglot_std_");
        check(noStdFile, "P42 D21: C# writes no std module file");
    }

    // ---- Extern-only modules emit nothing; a linked module gets its file even when nothing calls it ----
    {
        EmitResult math = compile("import { Math } from \"std.math\"\nfn root(): f64 => Math.sqrt(4.0)\n",
                                  findTarget("typescript"));
        check(math.ok && math.modules.empty() && !has(math.code, "__polyglot_std_"),
              "P42 D21: std.math (extern-only) gets no file and no import");
        // compileStd links io, math and collections; only std.io has emitted declarations.
        EmitResult linked = compileStd("fn f(): i32 => 1\n", findTarget("typescript"));
        const ModuleFile* io = stdFile(linked, "__polyglot_std_io");
        check(linked.ok && io && io->stdModule && stdFileCount(linked) == 1 && !has(linked.code, "__polyglot_std_io"),
              "P42 D21: a linked std.io gets its file although this root calls none of it (and is not imported)");
    }

    // ---- The basename prefix is reserved for the std module files ----
    {
        MapModuleResolver res({{"./__polyglot_std_x", "fn g(): i32 => 1\n"}});
        EmitResult r = compile("import { g } from \"./__polyglot_std_x\"\nfn f(): i32 => g()\n",
                               findTarget("typescript"), &res, LibConfig{}, "main.pg");
        bool named = false;
        for (const auto& d : r.diagnostics) named = named || has(d.message, "reserved basename prefix '__polyglot_std_'");
        check(!r.ok && named, "P42 D21: a user module named __polyglot_std_* is refused");
    }

    // ---- Routed output (crossDirImports): the std file follows the entry's directory ----
    {
        MapModuleResolver res({{"lib", modA}});
        LibConfig up;
        up.moduleOutputDir = [](const std::string& origin) {
            return origin.empty() ? std::string("C:/o/app") : std::string("C:/o/shared");
        };
        EmitResult r = compile("import \"std.strings\"\nimport { firstOf } from \"lib\"\n"
                               "fn pair(s: string): string => s.charAt(1) + firstOf(s)\n",
                               findTarget("typescript"), &res, up, "main.pg");
        check(r.ok && has(r.code, "from \"./__polyglot_std_strings\"") &&
                  has(moduleCode(r, "lib"), "from \"../app/__polyglot_std_strings\""),
              "P42 D21: a routed-apart module imports the std file from the entry's directory");
    }
}
