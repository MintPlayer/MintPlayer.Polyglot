// P47 (issues #129-#131): Polyglot libraries. PRD: docs/prd/issue-129-131-batch/.
// How Node and Python load the output is checked by a conformance program (import_unexported), the CLI smoke and
// tests/library. The checks here pin the import lines, so a red run names the cause.

#include "test_support.hpp"

namespace {

// #131 (D1): an import names only what its module emits on the target.
void a1UnexportedImports() {
    const std::string externClass =
        "extern class Numbers {\n  type {\n    actual(csharp) extern(\"double[]\")\n    actual(typescript) extern(\"Float64Array\")\n"
        "    actual(python) extern(\"list\")\n    actual(php) extern(\"array\")\n  }\n  constructor(n: i32) {\n"
        "    actual(csharp) extern(\"new double[$0]\")\n    actual(typescript) extern(\"new Float64Array($0)\")\n"
        "    actual(python) extern(\"([0.0] * $0)\")\n    actual(php) extern(\"array_fill(0, $0, 0.0)\")\n  }\n}\n";
    MapModuleResolver res({
        {"./numbers", externClass},
        {"./mixed", externClass + "fn three(): i32 => 3\nunion Shape {\n  Circle(r: i32)\n  Dot\n}\n"},
        {"./text", "extension fn string.after(n: i32): string {\n  actual(csharp) extern(\"$this.Substring($0)\")\n"
                   "  actual(typescript) extern(\"$this.substring($0)\")\n  actual(python) extern(\"$this[$0:]\")\n"
                   "  actual(php) extern(\"substr($this, $0)\")\n}\n"},
        {"./caps", "expect fn onlySharp(): i32\nactual(csharp) fn onlySharp(): i32 => 1\nfn two(): i32 => 2\n"},
    });
    struct Case { const char* what; const char* src; const char* gone; const char* module; const char* kept; };
    const Case cases[] = {
        {"an extern class", "import { Numbers } from \"./numbers\"\nfn make(): Numbers => Numbers(3)\n", "import { Numbers", "numbers", nullptr},
        {"a bound extension", "import { after } from \"./text\"\nfn cut(): string => \"abc\".after(1)\n", "import { after", "text", nullptr},
        {"an extern class beside a function", "import { Numbers, three } from \"./mixed\"\nfn make(): Numbers => Numbers(three())\n",
         "Numbers,", "mixed", "three"},
        {"an expect fn without an actual", "import { onlySharp, two } from \"./caps\"\nfn f(): i32 => two()\n", "onlySharp", "caps", "two"},
    };
    for (const char* t : {"typescript", "python"}) {
        for (const Case& c : cases) {
            EmitResult r = compile(c.src, findTarget(t), &res);
            const std::string tag = std::string("P47 #131: ") + c.what + " on " + t;
            check(r.ok, tag + " compiles" + (r.ok ? "" : " (" + firstErr(r) + ")"));
            check(!has(r.code, c.gone), tag + ": the name is not imported");
            const std::string line = std::string(t) == "python" ? std::string(".") + c.module + " import" : std::string("\"./") + c.module + "\"";
            check(has(r.code, line) == (c.kept != nullptr), tag + (c.kept ? ": the import of the other name stays" : ": the empty import is dropped"));
            if (c.kept) check(has(r.code, c.kept), tag + ": the emitted name is still imported");
        }
        // Every kind a module does emit stays importable: the filter must not eat a union, whose cases it knows too.
        EmitResult u = compile("import { Shape, Circle, three } from \"./mixed\"\nfn f(): Shape => Circle(three())\n", findTarget(t), &res);
        check(u.ok && has(u.code, "three"), std::string("P47 #131: a union and its case import as before on ") + t);
    }
    // A bare import names every name of the module, so it had the same leak on TS.
    EmitResult bare = compile("import \"./caps\"\nfn f(): i32 => two()\n", findTarget("typescript"), &res);
    check(bare.ok && has(bare.code, "import { two } from \"./caps\";"), "P47 #131: a bare import on TS leaves out an expect fn without an actual");
    for (const char* t : {"csharp", "php"}) {
        EmitResult r = compile(cases[2].src, findTarget(t), &res);
        check(r.ok, std::string("P47 #131: the mixed program compiles on ") + t + (r.ok ? "" : " (" + firstErr(r) + ")"));
    }
}

// #129 (D5, D6, D9, D25, D26): the library format.
void c1LibraryFormat() {
    namespace fs = std::filesystem;
    std::string lib, mod;
    check(cli::splitLibraryImport("circuits/part", lib, mod) && lib == "circuits" && mod == "part", "P47 D25: circuits/part is module part of library circuits");
    check(cli::splitLibraryImport("@mintplayer/circuits/geo/shapes", lib, mod) && lib == "@mintplayer/circuits" && mod == "geo/shapes",
          "P47 D26: a scoped name, and a module in a folder");
    bool refused = true;
    for (const char* s : {"./part", "../part", "std.math", "std", "circuits", "@mintplayer/circuits", "circuits/", "circuits/../x", "circuits//x", "a.b/x", ""})
        if (cli::splitLibraryImport(s, lib, mod)) { refused = false; std::cerr << "    accepted: " << s << "\n"; }
    check(refused, "P47 D25: a relative path, a std module, or a path that leaves the library names no library module");

    const fs::path tmp = fs::temp_directory_path() / "polyglot-p47-library";
    std::error_code ec;
    fs::remove_all(tmp, ec);
    for (const char* d : {"a/geo", "b/geo", "cfg", "bad"}) fs::create_directories(tmp / d, ec);
    cli::writeFile(tmp / "a" / "part.pg", "class Part {\n}\n");
    cli::writeFile(tmp / "a" / "geo" / "shapes.pg", "fn one(): i32 => 1\n");
    cli::writeFile(tmp / "b" / "part.pg", "class Part {\r\n}\r\n");
    cli::writeFile(tmp / "b" / "geo" / "shapes.pg", "fn one(): i32 => 1\r\n");
    std::string ha, hb, err;
    check(cli::librarySourceHash(tmp / "a", ha, err) && cli::librarySourceHash(tmp / "b", hb, err) && ha == hb && has(ha, "sha512-"),
          "P47 D9: the source hash does not depend on the line ends");
    cli::writeFile(tmp / "b" / "geo" / "shapes.pg", "fn one(): i32 => 2\n");
    check(cli::librarySourceHash(tmp / "b", hb, err) && ha != hb, "P47 D9: a changed source changes the hash");
    check(!cli::librarySourceHash(tmp / "cfg", hb, err) && has(err, "no .pg file"), "P47 D6: a library without sources is refused");

    cli::PolyglotLibrary l;
    l.name = "@mintplayer/circuits"; l.version = "1.2.0"; l.polyglot = "0.13.0"; l.sourceHash = ha; l.lib = {"math"}; l.libraries = {"other"};
    l.packages["csharp"] = {"MintPlayer.Circuits", {{"access", "public"}, {"namespace", "MintPlayer.Circuits"}}};
    l.packages["python"] = {"circuits", {}};
    const std::string text = cli::printLibraryManifest(l);
    cli::PolyglotLibrary back;
    check(cli::parseLibraryManifest(text, "m", back, err) && back.name == l.name && back.version == l.version && back.sourceHash == ha &&
              back.lib == l.lib && back.libraries == l.libraries && back.packages == l.packages,
          "P47 D6: the library manifest reads back as it was written (" + err + ")");
    std::string v2 = text;
    v2.replace(v2.find("\"formatVersion\": 1"), 18, "\"formatVersion\": 2");
    check(!cli::parseLibraryManifest(v2, "m", back, err) && has(err, "format version 2 is not supported"), "P47 D6: a newer format is refused by name");
    std::string extra = text;
    extra.replace(extra.find("{"), 1, "{\n  \"later\": true,");
    check(cli::parseLibraryManifest(extra, "m", back, err), "P47 D6: an unknown key is accepted (" + err + ")");

    cli::writeFile(tmp / "a" / cli::kLibraryManifest, text);
    check(cli::loadLibrary(tmp / "a", back, err) && back.dir == tmp / "a", "P47 D10: an installed library loads (" + err + ")");
    cli::writeFile(tmp / "b" / cli::kLibraryManifest, text);
    cli::PolyglotLibrary changed;
    check(!cli::loadLibrary(tmp / "b", changed, err) && has(err, "was changed after it was packed"), "P47 D9: changed sources are refused");

    std::map<std::string, cli::PolyglotLibrary> found;
    check(cli::addLibrary(found, back, err) && cli::addLibrary(found, back, err) && found.size() == 1, "P47 D9: one library found twice is one library");
    cli::PolyglotLibrary newer = back;
    newer.version = "1.3.0"; newer.sourceHash = "sha512-x";
    check(!cli::addLibrary(found, newer, err) && has(err, "different sources") && has(err, "1.2.0") && has(err, "1.3.0"), "P47 D9: two versions of one library are refused, naming both");
    newer.packages.erase("python");
    check(!cli::addLibrary(found, newer, err) && has(err, "two different libraries are called"), "P47 D26: two libraries with one name are refused");

    cli::writeFile(tmp / "cfg" / "pgconfig.json", R"({"targets":["csharp"],"library":{"name":"circuits","packages":{"csharp":"MintPlayer.Circuits"}}})");
    const cli::PgConfig pc = cli::loadPgConfig(tmp / "cfg");
    check(pc.errors.empty() && pc.library.name == "circuits" && pc.library.packages.at("csharp") == "MintPlayer.Circuits", "P47 D5: the library block is read");
    bool allRefused = true;
    for (const char* bad : {R"({"library":"circuits"})", R"({"library":{"name":"circuits"}})", R"({"library":{"name":"std","packages":{"csharp":"X"}}})",
                            R"({"library":{"name":"a.b","packages":{"csharp":"X"}}})", R"({"library":{"name":"a","packages":{}}})",
                            R"({"library":{"name":"a","packages":{"csharp":1}}})", R"({"library":{"name":"a","packages":{"csharp":"X"},"nme":1}})"}) {
        cli::writeFile(tmp / "bad" / "pgconfig.json", bad);
        if (cli::loadPgConfig(tmp / "bad").errors.empty()) { allRefused = false; std::cerr << "    accepted: " << bad << "\n"; }
    }
    check(allRefused, "P47 D5: a malformed library block is refused");
    fs::remove_all(tmp, ec);
}

} // namespace

void run_p47() {
    std::cout << "\n[P47 #129 the library format]\n";
    c1LibraryFormat();
    std::cout << "\n[P47 #131 imports name only what a module emits]\n";
    a1UnexportedImports();
}
