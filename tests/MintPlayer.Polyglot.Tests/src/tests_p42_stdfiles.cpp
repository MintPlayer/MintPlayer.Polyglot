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
        check(sf && has(sf->code, "export function _pg_string__charAt(self: string, index: number): string"),
              "P42 D21: the std file defines (and exports) the charAt guard");
        const std::string a = moduleCode(r, "a");
        const std::string imp = "import { _pg_string__charAt } from \"./__polyglot_std_strings\"";
        check(has(r.code, imp) && has(a, imp), "P42 D21: the entry and the user module both import the guard");
        check(!has(r.code, "function _pg_string__charAt") && !has(a, "function _pg_string__charAt"),
              "P42 D21: neither user file carries its own copy of the guard");
    }

    // ---- T9.2 (slice 2): a std CLASS is written once too — two TS modules reaching BinaryReader share it ----
    {
        MapModuleResolver res({{"./a", "import { Bytes, BinaryReader } from \"std.binary\"\n"
                                       "fn openReader(n: i32): BinaryReader => BinaryReader(Bytes(n))\n"}});
        EmitResult r = compile("import { BinaryReader } from \"std.binary\"\nimport { openReader } from \"./a\"\n"
                               "fn left(): i32 => openReader(4).remaining\nfn fresh(r: BinaryReader): i32 => r.position\n",
                               findTarget("typescript"), &res, LibConfig{}, "main.pg");
        const ModuleFile* bf = stdFile(r, "__polyglot_std_binary");
        const bool once = r.ok && bf && has(bf->code, "export class BinaryReader") && stdFileCount(r) == 1;
        std::string seen; // on failure, say what the compile produced instead
        if (!once) {
            seen = " [ok=" + std::string(r.ok ? "1" : "0") + "; files:";
            for (const auto& m : r.modules) seen += " " + m.basename + (m.stdModule ? "(std)" : "");
            for (const auto& d : r.diagnostics) seen += "; " + d.message;
            seen += "]";
        }
        check(once, "P42 D21: TS writes BinaryReader once, in __polyglot_std_binary" + seen);
        const std::string a = moduleCode(r, "a");
        check(has(a, "from \"./__polyglot_std_binary\"") && has(r.code, "from \"./__polyglot_std_binary\"") &&
                  !has(a, "class BinaryReader") && !has(r.code, "class BinaryReader"),
              "P42 D21: both user files import BinaryReader; neither carries the class");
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

    // ---- Slice 3: a name bound in a body is not a reference to another module's declaration ----
    // `Encoding._pg_fromTable(codePage: i32, …)` has a parameter named like the codepages dispatcher `codePage`. The
    // walker took the parameter for the function, so a root reaching the dispatcher gave std.encoding an import of
    // it: an ESM cycle (the page modules read `Encoding` before it was initialized), and bytes that depended on the
    // root. A parameter, a `let` and a lambda parameter each named after a function of a.pg import nothing.
    {
        auto importLinesName = [](const std::string& code, std::initializer_list<const char*> names) {
            std::size_t at = 0;
            while (at < code.size()) {
                std::size_t end = code.find('\n', at);
                if (end == std::string::npos) end = code.size();
                const std::string line = code.substr(at, end - at);
                if (line.find("import") != std::string::npos)
                    for (const char* n : names)
                        if (line.find(n) != std::string::npos) return true;
                at = end + 1;
            }
            return false;
        };
        MapModuleResolver res({{"./a", "fn total(): i32 => 1\nfn step(): i32 => 2\nfn item(): i32 => 3\n"
                                       "fn other(): i32 => 4\n"}});
        const char* src = "import { other } from \"./a\"\n"
                          "fn scale(total: i32): i32 {\n"
                          "  let step = total * 2\n"
                          "  let f = (item: i32) => item + step\n"
                          "  return f(other())\n"
                          "}\n";
        for (const char* t : {"typescript", "python", "php"}) {
            EmitResult r = compile(src, findTarget(t), &res, LibConfig{}, "main.pg");
            check(r.ok && has(r.code, "other") && !importLinesName(r.code, {"total", "step", "item"}),
                  std::string("P42 slice 3: a parameter, a let and a lambda parameter named after another module's "
                              "functions import nothing on ") + t);
        }
        const char* rootA = "import { codePage } from \"std.encoding.codepages\"\nfn known(cp: i32): bool => codePage(cp) != null\n";
        const char* rootB = "import { Encoding } from \"std.encoding\"\nfn page(e: Encoding): i32 => e.codePage\n";
        for (const char* t : {"typescript", "python", "php"}) {
            EmitResult a = compile(rootA, findTarget(t), nullptr, LibConfig{}, "a.pg");
            EmitResult b = compile(rootB, findTarget(t), nullptr, LibConfig{}, "b.pg");
            const std::string sa = moduleCode(a, "__polyglot_std_encoding"), sb = moduleCode(b, "__polyglot_std_encoding");
            check(a.ok && b.ok && !sa.empty() && sa == sb && !has(sa, "__polyglot_std_encoding_codepages"),
                  std::string("P42 slice 3: std.encoding's file is the same from a root reaching the codepages dispatcher "
                              "and imports no page module, on ") + t);
        }
    }

    // ---- Python imports the guard by name; PHP requires the file and guards its functions ----
    {
        MapModuleResolver res({{"./a", modA}});
        EmitResult py = compile(entry, findTarget("python"), &res, LibConfig{}, "main.pg");
        check(py.ok && has(py.code, "from .__polyglot_std_strings import _pg_string__charAt") &&
                  has(moduleCode(py, "a"), "from .__polyglot_std_strings import _pg_string__charAt") &&
                  has(moduleCode(py, "__polyglot_std_strings"), "def _pg_string__charAt"),
              "P42 D21: Python files import the guard from the std module file");
        EmitResult php = compile(entry, findTarget("php"), &res, LibConfig{}, "main.pg");
        const std::string phpStd = moduleCode(php, "__polyglot_std_strings");
        check(php.ok && has(php.code, "require_once __DIR__ . '/__polyglot_std_strings.php';") &&
                  has(moduleCode(php, "a"), "require_once __DIR__ . '/__polyglot_std_strings.php';"),
              "P42 D21: PHP files require the std module file");
        // Copies in two output directories can both be loaded into one PHP process: a guard keeps the second
        // definition from being a fatal redeclaration.
        check(has(phpStd, "class_exists(__NAMESPACE__.'\\\\StdStringsModule', false)") &&
                  !has(php.code, "function _pg_string__charAt"),
              "P42 D21 / P43 D18: PHP guards the std module's class with class_exists");
    }

    // ---- C# is not a per-file-prelude target: std stays in the entry, no std module file ----
    {
        MapModuleResolver res({{"./a", modA}});
        EmitResult cs = compile(entry, findTarget("csharp"), &res, LibConfig{}, "main.pg");
        bool noStdFile = cs.ok;
        for (const auto& m : cs.modules) noStdFile = noStdFile && !m.stdModule && !has(m.basename, "__polyglot_std_");
        check(noStdFile, "P42 D21: C# writes no std module file");
    }

    // ---- A linked std module gets its file even when nothing calls it; only a file whose code is called is imported ----
    {
        EmitResult math = compile("import { Math } from \"std.math\"\nfn root(): f64 => Math.sqrt(4.0)\n",
                                  findTarget("typescript"));
        // P45: std.math has code of its own now (compareProducts, roundHalfAwayFromZero), so it gets a file. A root
        // that calls only its bindings still does not import it.
        check(math.ok && stdFile(math, "__polyglot_std_math") && stdFileCount(math) == 1 &&
                  !has(math.code, "__polyglot_std_"),
              "P42 D21: a root that uses only std.math's bindings does not import its file");
        // compileStd links io, math and collections, which all have emitted declarations.
        EmitResult linked = compileStd("fn f(): i32 => 1\n", findTarget("typescript"));
        const ModuleFile* io = stdFile(linked, "__polyglot_std_io");
        const ModuleFile* col = stdFile(linked, "__polyglot_std_collections");
        check(linked.ok && io && io->stdModule && col && col->stdModule && stdFileCount(linked) == 3 &&
                  !has(linked.code, "__polyglot_std_io") && !has(linked.code, "__polyglot_std_collections"),
              "P42 D21: a linked std.io and std.collections get their files although this root calls none of them "
              "(and imports neither)");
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

    // ---- Routed output (crossDirImports): the std file is in the host's shared directory (P43 D11) ----
    {
        MapModuleResolver res({{"lib", modA}});
        LibConfig up;
        up.moduleOutputDir = [](const std::string& origin) {
            if (origin.rfind("std.", 0) == 0) return std::string("C:/o"); // the host's answer for a std origin
            return origin.empty() ? std::string("C:/o/app") : std::string("C:/o/shared");
        };
        EmitResult r = compile("import \"std.strings\"\nimport { firstOf } from \"lib\"\n"
                               "fn pair(s: string): string => s.charAt(1) + firstOf(s)\n",
                               findTarget("typescript"), &res, up, "main.pg");
        check(r.ok && has(r.code, "from \"../__polyglot_std_strings\"") &&
                  has(moduleCode(r, "lib"), "from \"../__polyglot_std_strings\""),
              "P43 D11: every routed file imports the std file from the shared directory");
        EmitResult py = compile("import \"std.strings\"\nimport { firstOf } from \"lib\"\n"
                                "fn pair(s: string): string => s.charAt(1) + firstOf(s)\n",
                                findTarget("python"), &res, up, "main.pg");
        check(py.ok && has(py.code, "from ..__polyglot_std_strings import") && has(py.code, "from ..shared.lib import firstOf") &&
                  has(moduleCode(py, "lib"), "from ..__polyglot_std_strings import"),
              "P43 D13: Python climbs package-relative to the shared directory's std file");
    }

    // ==== Name collisions among the generated files ====

    // A bodied library (prelude) extension is `_pg_<Receiver>__<name>`: the double underscore keeps it apart from
    // the plugins' own `_pg_<name>` helpers. `u16.has` used to be `_pg_u16_has`, which is the Python UTF-16
    // `contains` helper, so the later definition would silently have replaced the other.
    {
        MapModuleResolver res({{"acme.flags", "extension fn u16.has(bit: u16): bool => this == bit\n"}});
        EmitResult py = compile("fn f(n: u16): bool => n.has(n)\n", findTarget("python"), &res,
                                LibConfig{{"acme.flags"}}, "main.pg");
        check(py.ok && has(allCode(py), "def _pg_u16__has(") && !has(allCode(py), "def _pg_u16_has(self, bit"),
              "P42 D21: a library's u16.has is emitted as _pg_u16__has, not the Python helper's _pg_u16_has");
    }

    // Two generated names that differ only in case are refused: PHP function names are case-insensitive.
    {
        MapModuleResolver res({{"acme.flags", "record Flags(v: i32)\nrecord FLAGS(v: i32)\n"
                                              "extension fn Flags.on(): bool => this.v != 0\n"
                                              "extension fn FLAGS.on(): bool => this.v != 0\n"}});
        EmitResult r = compile("fn f(): i32 => 1\n", findTarget("typescript"), &res, LibConfig{{"acme.flags"}},
                               "main.pg");
        bool named = false, ice = false;
        for (const auto& d : r.diagnostics) {
            named = named || (has(d.message, "_pg_Flags__on") && has(d.message, "_pg_FLAGS__on") &&
                              has(d.message, "differ only in case"));
            ice = ice || has(d.message, "internal compiler error");
        }
        check(!r.ok && named && !ice,
              "P42 D21: generated function names differing only in case are refused as a user error, not an ICE");
    }

    // The reserved prefix and the basename uniqueness check fold case: on a case-insensitive filesystem
    // `__POLYGLOT_STD_x` is a std file's name and `Util`/`util` are one file.
    {
        MapModuleResolver res({{"./__POLYGLOT_STD_x", "fn g(): i32 => 1\n"}});
        EmitResult r = compile("import { g } from \"./__POLYGLOT_STD_x\"\nfn f(): i32 => g()\n",
                               findTarget("typescript"), &res, LibConfig{}, "main.pg");
        bool named = false;
        for (const auto& d : r.diagnostics) named = named || has(d.message, "reserved basename prefix '__polyglot_std_'");
        check(!r.ok && named, "P42 D21: the reserved std basename prefix is matched case-insensitively");
    }
    {
        MapModuleResolver res({{"./Util", "fn a(): i32 => 1\n"}, {"./sub/util", "fn b(): i32 => 2\n"}});
        EmitResult r = compile("import { a } from \"./Util\"\nimport { b } from \"./sub/util\"\nfn f(): i32 => a() + b()\n",
                               findTarget("typescript"), &res, LibConfig{}, "main.pg");
        bool named = false;
        for (const auto& d : r.diagnostics) named = named || has(d.message, "two imported modules share the basename");
        check(!r.ok && named, "P42 D21: module basenames differing only in case are refused (one file on Windows/macOS)");
    }

    // The CLI refuses an entry (named after its input) or a routed output that takes a reserved name; the std and
    // prelude files themselves keep theirs.
    {
        namespace fs = std::filesystem;
        const fs::path proj = (fs::temp_directory_path() / "p42-reserved" / "proj").lexically_normal();
        cli::PgConfig pc;
        EmitResult fake;
        fake.ok = true;
        fake.code = "entry";
        ModuleFile sf{"__polyglot_std_strings", "std", "std.strings", {}};
        sf.stdModule = true;
        fake.modules.push_back(sf);
        std::vector<fs::path> outs;
        std::string err;
        check(!cli::resolveClosureOutputs(pc, false, proj / "__Polyglot_Std_strings.pg", fake, "typescript", ".ts", proj,
                                          outs, err) &&
                  has(err, "takes a name reserved for Polyglot's own files"),
              "P42 D21: an entry named like a std module file is refused before anything is written");
        check(cli::resolveClosureOutputs(pc, false, proj / "main.pg", fake, "typescript", ".ts", proj, outs, err) &&
                  outs.size() == 2 && outs[1] == proj / "__polyglot_std_strings.ts",
              "P42 D21: the std module file itself is routed beside the entry under its reserved name");
        pc.found = true;
        pc.dir = proj;
        pc.include.push_back({"**/*.pg", {"typescript"}, "web/__polyglot_prelude"});
        check(!cli::resolveClosureOutputs(pc, false, proj / "main.pg", fake, "typescript", ".ts", proj, outs, err) &&
                  has(err, "change the include rule's output template"),
              "P42 D21: an include rule whose output template takes a reserved name is refused");
    }

    // The plugin loader keeps the compiler's generated shape out of prelude helpers.
    {
        const SpecLoadResult bad = loadBackendSpec(
            R"({"name":"x","assignmentOrder":"targetFirst","preludes":{"h":"def _pg_string__charAt(s):\n    return s\n"}})");
        bool named = false;
        for (const auto& e : bad.errors) named = named || (has(e, "prelude 'h'") && has(e, "_pg_string__charAt"));
        check(!bad.ok && named, "P42 D21: a prelude helper spelled _pg_<Owner>__<member> is refused at load");
        const SpecLoadResult good = loadBackendSpec(
            R"({"name":"x","assignmentOrder":"targetFirst","preludes":{"h":"def _pg_u16_has(s):\n    return __pg_t1\n"}})");
        check(good.ok, "P42 D21: `_pg_<name>` helpers and `__pg` temporaries still load");
    }
}
