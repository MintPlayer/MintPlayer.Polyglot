// P47 (issues #129-#131): Polyglot libraries. PRD: docs/prd/issue-129-131-batch/.
// How Node and Python load the output is checked by a conformance program (import_unexported), the CLI smoke and
// tests/library. The checks here pin the import lines, so a red run names the cause.

#include <chrono>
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

// Serves `circuits/<module>` from /libs/circuits and `./<module>` from /app.
class TwoRootResolver : public ModuleResolver {
public:
    std::map<std::string, std::string> files;
    std::optional<std::string> locate(const std::string& spec, const std::string& importer) override {
        std::string path;
        if (spec.rfind("./", 0) == 0) path = (importer.rfind("/libs/", 0) == 0 ? importer.substr(0, importer.rfind('/')) : std::string("/app")) + spec.substr(1) + ".pg";
        else path = "/libs/" + spec + ".pg";
        if (!files.count(path)) return std::nullopt;
        return path;
    }
    std::optional<std::string> read(const std::string& canon) override {
        auto it = files.find(canon);
        if (it == files.end()) return std::nullopt;
        return it->second;
    }
};

// #129 (D12, D13, D16, D18): a library's module is checked, not emitted, and the output refers to its package.
void c2ExternalModules() {
    TwoRootResolver res;
    res.files["/libs/circuits/geo/part.pg"] =
        "import { half } from \"./util\"\nconst GMIN: f64 = 0.5\nclass Part {\n  open fn load(): f64 => half(3.0)\n}\nfn twice(p: Part): f64 => p.load() * 2.0\n";
    res.files["/libs/circuits/geo/util.pg"] = "fn half(x: f64): f64 => x / 2.0\n";
    res.files["/app/part.pg"] = "fn own(): f64 => 4.0\n"; // the same file name as the library's module (D18)
    const char* entry =
        "import { GMIN, Part, twice } from \"circuits/geo/part\"\nimport { own } from \"./part\"\n"
        "class Bulb : Part {\n  override fn load(): f64 => GMIN\n}\nfn total(): f64 => twice(Bulb()) + own()\n";
    const std::map<std::string, std::string> roots = {
        {"csharp", "MintPlayer.Circuits"}, {"typescript", "@x/circuits"}, {"python", "circuits"}, {"php", "x/circuits"}};
    auto config = [&](bool published) {
        LibConfig lib;
        lib.sourceRoot = "/app";
        lib.targetOptions = [](const std::string& t, const std::string&) -> std::map<std::string, std::string> {
            if (t == "csharp") return {{"namespace", "App"}, {"access", "public"}};
            if (t == "php") return {{"namespace", "App"}};
            if (t == "typescript") return {{"importExtension", "js"}};
            return {};
        };
        lib.externalModule = [&roots, published](const std::string& t, const std::string& origin) -> std::optional<ExternalModule> {
            const std::string root = "/libs/circuits";
            if (origin.rfind(root + "/", 0) != 0) return std::nullopt;
            ExternalModule x;
            x.library = "circuits";
            x.sourceRoot = root;
            x.module = origin.substr(root.size() + 1, origin.size() - root.size() - 4);
            if (published) x.importRoot = roots.at(t);
            if (t == "csharp") x.options = {{"namespace", "MintPlayer.Circuits"}, {"access", "public"}};
            if (t == "php") x.options = {{"namespace", "Circuits"}};
            return x;
        };
        return lib;
    };
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        EmitResult r = compile(entry, findTarget(t), &res, config(true), "/app/main.pg");
        const std::string tag = std::string("P47 #129: on ") + t;
        check(r.ok, tag + " a class of another library can be derived from" + (r.ok ? "" : " (" + firstErr(r) + ")"));
        bool emitted = false, ownEmitted = false;
        for (const auto& m : r.modules) {
            emitted = emitted || has(m.code, "twice") || has(m.code, "GMIN");
            ownEmitted = ownEmitted || has(m.code, "own");
        }
        check(!emitted && ownEmitted, tag + " the library's modules are not emitted, a file of the same name is");
        const std::string name = t;
        if (name == "csharp")
            check(has(r.code, "class Bulb : global::MintPlayer.Circuits.Geo.Part") && has(r.code, "global::MintPlayer.Circuits.Geo.PartModule.GMIN") &&
                      has(r.code, "global::MintPlayer.Circuits.Geo.PartModule.twice("), tag + " references use the library's namespace");
        else if (name == "typescript")
            check(has(r.code, "from \"@x/circuits/geo/part\";") && has(r.code, "from \"./part.js\";"),
                  tag + " the import names the package, without the extension of relative imports");
        else if (name == "python")
            check(has(r.code, "from circuits.geo.part import") && has(r.code, "from .part import"), tag + " the import names the package");
        else
            check(has(r.code, "\\Circuits\\Geo\\Part") && has(r.code, "\\Circuits\\Geo\\PartModule::twice(") && !has(r.code, "circuits/geo"),
                  tag + " references use the library's namespace, and Composer loads the file");
        EmitResult missing = compile(entry, findTarget(t), &res, config(false), "/app/main.pg");
        check(!missing.ok && has(firstErr(missing), "library 'circuits' is not published for target"), tag + " a library without a package for the target is refused");
        if (name == "csharp") continue; // it always needs the library's DLL
        LibConfig app = config(false); // D14: an application generates it, in a folder of its own
        app.externalModule = [base = app.externalModule](const std::string& target, const std::string& origin) {
            std::optional<ExternalModule> x = base(target, origin);
            if (x) x->generate = true;
            return x;
        };
        app.moduleOutputDir = [](const std::string& origin) {
            return origin.rfind("/libs/", 0) == 0 ? std::string("/out/libraries/circuits/geo") : std::string("/out");
        };
        EmitResult own = compile(entry, findTarget(t), &res, app, "/app/main.pg");
        std::string all;
        for (const auto& m : own.modules) all += m.code;
        check(own.ok && has(all, "twice") && has(all, "GMIN") && has(all, "own"), tag + " an application generates a library that is not published for it (" + firstErr(own) + ")");
        check(has(own.code, name == "typescript" ? "from \"./libraries/circuits/geo/part.js\"" : name == "python" ? "from .libraries.circuits.geo.part import"
                                                                                                      : "\\App\\Libraries\\Circuits\\Geo\\PartModule::twice("),
              tag + " its own copy has a place and a name of its own");
    }
    // D16: a public library's `let` is readable from another assembly; without `access` it stays internal.
    LibConfig pub;
    pub.targetOptions = [](const std::string&, const std::string&) { return std::map<std::string, std::string>{{"access", "public"}}; };
    check(has(compile("const A: f64 = 0.5\nfn f(): f64 => A\n", findTarget("csharp"), nullptr, pub).code, "public static readonly double A") &&
              has(compile("const A: f64 = 0.5\nfn f(): f64 => A\n", findTarget("csharp")).code, "internal static readonly double A"),
          "P47 D16: a C# module value has the module's access");
}

// #129 (D25-D27): a relative path is a file next to the importer; any other path names a library.
void c3ImportRule() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = fs::weakly_canonical(fs::temp_directory_path(), ec) / "polyglot-p47-imports";
    fs::remove_all(base, ec);
    fs::create_directories(base / "geo", ec);
    fs::create_directories(base / "app", ec);
    cli::writeFile(base / "pgconfig.json", "{ \"targets\": [\"csharp\"] }");
    cli::writeFile(base / "geo" / "shapes.pg", "import { half } from \"./util\"\nfn one(): f64 => half(2.0)\n");
    cli::writeFile(base / "geo" / "util.pg", "fn half(x: f64): f64 => x / 2.0\n");
    cli::FileModuleResolver r(base / "app");
    auto build = [&](const std::string& spec) {
        LibConfig lib;
        lib.sourceRoot = base.string(); // as the CLI does: the pgconfig's folder
        return compile("import { one } from \"" + spec + "\"\nfn two(): f64 => one() * 2.0\n", findTarget("csharp"), &r, lib,
                       (base / "app" / "main.pg").string());
    };
    EmitResult ok = build("../geo/shapes");
    check(ok.ok, "P47 #129: a relative import loads the file, and that file's own import is relative to it (" + firstErr(ok) + ")");
    for (const char* old : {"geo.shapes", "geo/shapes"})
        check(has(firstErr(build(old)), std::string("unknown module '") + old + "': a file is imported by its relative path: write \"../geo/shapes\""),
              std::string("P47 #129: the old import form '") + old + "' is refused with the path to write");
    check(has(firstErr(build("@x/circuits/part")), "no Polyglot library '@x/circuits' was found"), "P47 #129: an unknown library is named");
    check(has(firstErr(build("circuits")), "names a module of a Polyglot library"), "P47 #129: a library name without a module says what to write");
    check(has(firstErr(build("./nothing")), "unknown module './nothing'"), "P47 #129: a missing file is an unknown module");
    check(!r.candidate("circuits/part", "") && r.candidate("./x", "") == (base / "app" / "x.pg").lexically_normal(),
          "P47 #129: watch mode polls the missing file of a relative import only");
    fs::remove_all(base, ec);
}

// #129 (D8, D9, D11, S6): installed libraries are found on disk, per package manager, and checked against their hash.
void c5FindLibraries() {
    namespace fs = std::filesystem;
    std::error_code ec;
    const fs::path base = fs::weakly_canonical(fs::temp_directory_path(), ec) / "polyglot-p47-libraries";
    fs::remove_all(base, ec);
    // Writes the `polyglot/` folder of a package, as `polyglot pack` will.
    auto install = [&](const fs::path& package, const std::string& name, const std::string& version,
                       const std::map<std::string, std::string>& sources, const std::vector<std::string>& ambient = {}) {
        const fs::path dir = package / cli::kLibraryFolder;
        for (const auto& [file, text] : sources) {
            fs::create_directories((dir / file).parent_path(), ec);
            cli::writeFile(dir / file, text);
        }
        cli::PolyglotLibrary l;
        l.name = name;
        l.version = version;
        l.polyglot = "0.13.0";
        l.lib = ambient;
        l.packages = {{"typescript", {name, {}}}, {"python", {"circuits", {}}},
                      {"csharp", {"X.Circuits", {{"namespace", "X.Circuits"}, {"access", "public"}}}}};
        std::string err;
        cli::librarySourceHash(dir, l.sourceHash, err);
        cli::writeFile(dir / cli::kLibraryManifest, cli::printLibraryManifest(l));
    };
    const std::map<std::string, std::string> part = {{"geo/part.pg", "fn side(area: f64): f64 => Math.sqrt(area)\n"}};
    const fs::path app = base / "repo" / "app";
    fs::create_directories(app, ec);
    auto located = [&](const fs::path& from, const std::string& spec, std::vector<fs::path> given = {}) {
        cli::FileModuleResolver r(from, std::make_shared<cli::LibraryFinder>(from, std::move(given)));
        const auto at = r.locate(spec, "");
        return at ? fs::path(*at).lexically_relative(base).generic_string() : "none: " + r.explain(spec, "");
    };

    // npm: scoped, in a parent folder (a workspace)
    install(base / "repo" / "node_modules" / "@x" / "circuits", "@x/circuits", "1.0.0", part, {"math"});
    check(located(app, "@x/circuits/geo/part") == "repo/node_modules/@x/circuits/polyglot/geo/part.pg", "P47 #129: an npm package is found from a folder below");
    check(has(located(app, "@x/circuits/geo/nothing"), "library '@x/circuits' has no module 'geo/nothing'"), "P47 #129: a missing module names the library");
    check(has(located(app, "other/part"), "no Polyglot library 'other' was found"), "P47 #129: an unknown library is refused");

    // The whole path: S6's ambient `math` is visible in the library, and not in the project; nothing of the library is emitted.
    {
        auto finder = std::make_shared<cli::LibraryFinder>(app);
        cli::FileModuleResolver r(app, finder);
        LibConfig lib;
        lib.sourceRoot = app.string();
        lib.externalModule = cli::externalModules(finder, true);
        lib.forbiddenIdentifiers = {{"*", "area"}};
        const std::string use = "import { side } from \"@x/circuits/geo/part\"\nfn f(): f64 => side(4.0)\n";
        const std::map<std::string, std::string> refs = {{"typescript", "from \"@x/circuits/geo/part\""}, {"python", "from circuits.geo.part import"},
                                                         {"csharp", "global::X.Circuits.Geo.PartModule.side("}};
        for (const auto& [t, ref] : refs) {
            EmitResult e = compile(use, findTarget(t), &r, lib, (app / "main.pg").string());
            bool emitted = false;
            for (const auto& m : e.modules) emitted = emitted || (has(m.sourcePath, "part") && !m.stdModule);
            check(e.ok && has(e.code, ref) && !emitted, "P47 #129: on " + t + " an installed library is used, not generated (" + firstErr(e) + ")");
        }
        EmitResult php = compile(use, findTarget("php"), &r, lib, (app / "main.pg").string());
        check(php.ok && !php.modules.empty(), "P47 D14: an application generates an installed library without a PHP package (" + firstErr(php) + ")");
        LibConfig asLibrary = lib;
        asLibrary.externalModule = cli::externalModules(finder, false);
        php = compile(use, findTarget("php"), &r, asLibrary, (app / "main.pg").string());
        check(has(firstErr(php), "is not published for target 'php'"), "P47 #129: in a library, an installed library without a PHP package is refused on php");
        EmitResult leak = compile("import { side } from \"@x/circuits/geo/part\"\nfn f(): f64 => Math.sqrt(side(4.0))\n", findTarget("typescript"),
                                  &r, lib, (app / "main.pg").string());
        check(!leak.ok && has(firstErr(leak), "Math"), "P47 S6: a library's ambient std modules do not leak into the project");
    }

    // Composer and pip; the nearest folder wins
    install(app / "vendor" / "x" / "resistors", "resistors", "1.0.0", part);
    check(located(app, "resistors/geo/part") == "repo/app/vendor/x/resistors/polyglot/geo/part.pg", "P47 #129: a Composer package is found");
    for (const char* site : {"Lib/site-packages", "lib/python3.13/site-packages"}) {
        const fs::path proj = base / (std::string("py-") + (site[0] == 'L' ? "win" : "posix"));
        install(proj / ".venv" / site / "coils", "coils", "1.0.0", part);
        install(proj / ".venv" / site / "mintplayer" / "diodes", "diodes", "1.0.0", part);
        cli::writeFile(proj / ".venv" / "pyvenv.cfg", "home = x\n");
        check(has(located(proj, "coils/geo/part"), "coils/polyglot/geo/part.pg") && has(located(proj, "diodes/geo/part"), "mintplayer/diodes/polyglot"),
              std::string("P47 S11: a pip package is found in ") + site);
    }

    // D9: the npm and the pip package of one library agree, or the build stops
    install(app / "vendor" / "x" / "circuits", "@x/circuits", "1.0.0", part, {"math"});
    check(has(located(app, "@x/circuits/geo/part"), "geo/part.pg") && !has(located(app, "@x/circuits/geo/part"), "none"),
          "P47 D9: two packages with the same sources are one library");
    install(app / "vendor" / "x" / "circuits", "@x/circuits", "1.1.0", {{"geo/part.pg", "fn side(area: f64): f64 => area\n"}});
    check(has(located(app, "@x/circuits/geo/part"), "have different sources") && has(located(app, "@x/circuits/geo/part"), "1.1.0"),
          "P47 D9: two packages with different sources stop the build, with both versions");

    // A folder by hand, a changed source, and a library that uses another one (nested, as npm installs a second version)
    install(base / "loose", "loose", "1.0.0", part);
    check(located(app, "loose/geo/part", {base / "loose"}) == "loose/polyglot/geo/part.pg" &&
              located(app, "loose/geo/part", {base / "loose" / "polyglot"}) == "loose/polyglot/geo/part.pg",
          "P47 D11: a library can be given by its folder");
    check(has(located(app, "loose/geo/part", {base / "nowhere"}), "nowhere"), "P47 D11: a given folder without a library is named");
    cli::writeFile(base / "loose" / "polyglot" / "geo" / "part.pg", "fn side(area: f64): f64 => 0.0\n");
    check(has(located(app, "loose/geo/part", {base / "loose"}), "was changed after it was packed"), "P47 D9: changed sources are refused");
    const fs::path outer = app / "node_modules" / "outer";
    install(outer, "outer", "1.0.0", {{"a.pg", "import { side } from \"inner/geo/part\"\nfn a(): f64 => side(1.0)\n"}});
    install(outer / "node_modules" / "inner", "inner", "2.0.0", part, {"math"});
    {
        cli::FileModuleResolver r(app, std::make_shared<cli::LibraryFinder>(app));
        const auto a = r.locate("outer/a", "");
        const auto inner = a ? r.locate("inner/geo/part", *a) : std::nullopt;
        check(inner && has(fs::path(*inner).generic_string(), "outer/node_modules/inner/polyglot/geo/part.pg"),
              "P47 D11: a library's own library is found from its package");
    }
    // NuGet: the packages that a restore lists, and the packed folder of a referenced project
    {
        const fs::path net = base / "net";
        install(net / "cache" / "acme.core" / "1.0.0", "acme", "1.0.0", part);
        for (const char* cfg : {"Release", "Debug"}) {
            const fs::path obj = net / "Lib" / "obj" / cfg / "net10.0";
            const bool old = std::string(cfg) == "Release";
            install(obj, "acmelib", "1.0.0", {{"geo/part.pg", old ? "fn side(area: f64): f64 => 0.0\n" : "fn side(area: f64): f64 => area\n"}});
            fs::rename(obj / cli::kLibraryFolder, obj / cli::kProjectLibraryFolder, ec);
            if (old) {
                const fs::path m = obj / cli::kProjectLibraryFolder / cli::kLibraryManifest;
                fs::last_write_time(m, fs::last_write_time(m, ec) - std::chrono::hours(1), ec);
            }
        }
        const std::string at = net.generic_string();
        const std::string assets = "{\"libraries\":{\"Acme.Core/1.0.0\":{\"type\":\"package\",\"path\":\"acme.core/1.0.0\",\"files\":[\"polyglot/polyglot-library.json\"]},"
                                   "\"Other/1.0.0\":{\"type\":\"package\",\"path\":\"other/1.0.0\",\"files\":[\"lib/x.dll\"]},"
                                   "\"Lib/1.0.0\":{\"type\":\"project\",\"path\":\"../Lib/Lib.csproj\"}},"
                                   "\"packageFolders\":{\"" + at + "/cache/\":{}},\"project\":{\"restore\":{\"projectPath\":\"" + at + "/App/App.csproj\"}}}";
        fs::create_directories(net / "App" / "obj", ec);
        fs::create_directories(net / "Elsewhere", ec);
        cli::writeFile(net / "App" / "obj" / cli::kNugetAssets, assets);
        check(located(net / "App", "acme/geo/part") == "net/cache/acme.core/1.0.0/polyglot/geo/part.pg", "P47 #129: a NuGet package is found through the restore");
        check(located(net / "App", "acmelib/geo/part") == "net/Lib/obj/Debug/net10.0/polyglot-library/geo/part.pg",
              "P47 #129: a referenced project is found, as it was packed last");
        const fs::path release = net / "Lib" / "obj" / "Release" / "net10.0" / cli::kProjectLibraryFolder;
        check(located(net / "App", "acmelib/geo/part", {release}) == "net/Lib/obj/Release/net10.0/polyglot-library/geo/part.pg",
              "P47 #129: the folder that MSBuild passes wins over the newest one");
        const fs::path file = net / "App" / "obj" / cli::kNugetAssets;
        check(located(net / "Elsewhere", "acme/geo/part", {file}) == "net/cache/acme.core/1.0.0/polyglot/geo/part.pg" &&
                  has(located(net / "Elsewhere", "acmelib/geo/part", {file}), "no Polyglot library"),
              "P47 #129: a given project.assets.json brings its packages only");
    }
    fs::create_directories(base / "cfg", ec);
    cli::writeFile(base / "cfg" / "pgconfig.json", "{ \"targets\": [\"csharp\"], \"libraries\": [\"../loose\"] }");
    const cli::PgConfig pc = cli::loadPgConfig(base / "cfg");
    check(pc.errors.empty() && pc.libraries.size() == 1 && pc.libraries[0] == (base / "loose").lexically_normal(), "P47 D11: `libraries` is relative to its pgconfig.json");
    cli::writeFile(base / "cfg" / "pgconfig.json", "{ \"libraries\": \"../loose\" }");
    check(!cli::loadPgConfig(base / "cfg").errors.empty(), "P47 D11: `libraries` must be an array");
    fs::remove_all(base, ec);
}

// #129 (D19, D20): a library takes its std types from one shared package; every other project keeps its output.
void d1StdPackage() {
    const std::string src =
        "import \"std.collections\"\nclass Part {\n  open fn load(): Option<f64> => Some(1.5)\n}\n"
        "fn names(): Set<string> {\n  let s = Set<string>()\n  s.add(\"r1\")\n  print(\"x\")\n  return s\n}\n";
    auto config = [](StdPackage mode) {
        LibConfig lib;
        lib.libs = {"io"};
        lib.stdPackage = mode;
        lib.sourceRoot = "/app";
        lib.targetOptions = [](const std::string& t, const std::string&) -> std::map<std::string, std::string> {
            if (t == "csharp") return {{"namespace", "App"}, {"access", "public"}};
            if (t == "php") return {{"namespace", "App"}};
            return {};
        };
        return lib;
    };
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        const std::string name = t, tag = "P47 D19: on " + name;
        EmitResult r = compile(src, findTarget(t), nullptr, config(StdPackage::Use), "/app/geo/part.pg");
        std::string own; // the std functions that this project generates for itself
        for (const auto& m : r.modules) if (m.stdModule || m.sharedPrelude) own += m.code;
        check(r.ok && !has(own + r.code, "class Set") && !has(own + r.code, "record Option"), tag + " no std type is generated (" + firstErr(r) + ")");
        if (name == "csharp")
            check(has(r.code, "namespace App.Geo;\nusing global::MintPlayer.Polyglot.Std;") && has(r.code, "Option<double> load()") &&
                      !has(own, "public static partial class PolyglotStd"), tag + " the std types come from the package's namespace, and the functions are internal");
        else if (name == "typescript")
            check(has(r.code, "import { Set } from \"@mintplayer/polyglot-std/collections\"") && has(r.code, "import { print } from \"./__polyglot_std_io\"") && has(own, "function print"),
                  tag + " the types are the package's, the functions the project's");
        else if (name == "python")
            check(has(r.code, "from mintplayer_polyglot_std.collections import Set") && has(r.code, "__polyglot_std_io import print") && has(own, "def print"),
                  tag + " the types are the package's, the functions the project's");
        else
            check(has(r.code, "use MintPlayer\\Polyglot\\Std\\Set;") && has(r.code, "\\App\\StdIoModule::print_(") && has(own, "class StdIoModule"),
                  tag + " the types are the package's, the functions the project's");
        EmitResult plain = compile(src, findTarget(t), nullptr, config(StdPackage::None), "/app/geo/part.pg");
        std::string all = plain.code;
        for (const auto& m : plain.modules) all += m.code;
        check(plain.ok && !has(all, "polyglot-std") && !has(all, "polyglot_std.") && !has(all, "Polyglot.Std;") && !has(all, "Polyglot\\Std"),
              tag + " a project without a library does not refer to the package");

        // A std file's text does not depend on what else the build uses (R1), also where it names the package's types.
        const std::string pages = "import { codePage } from \"std.encoding.codepages\"\nfn f(): bool => codePage(1252) != null\n";
        EmitResult one = compile(pages, findTarget(t), nullptr, config(StdPackage::Use), "/app/geo/part.pg");
        EmitResult two = compile("import { Fixed } from \"std.money\"\nimport { Set } from \"std.collections\"\n" + pages, findTarget(t), nullptr, config(StdPackage::Use), "/app/geo/part.pg");
        bool same = one.ok && two.ok;
        std::string why = firstErr(one) + firstErr(two);
        if (name != "csharp")
            for (const auto& m : one.modules)
                for (const auto& n : two.modules)
                    if (m.stdModule && n.basename == m.basename && n.code != m.code) { same = false; why += m.basename + " "; }
        check(same, tag + " a std file has the same text in every build (" + why + ")");

        // The package: the types, and of the functions only what the types call.
        EmitResult p = compileStdPackage(findTarget(t), config(StdPackage::None));
        std::map<std::string, std::string> files;
        std::string code;
        for (const auto& m : p.modules) { files[m.basename] = m.code; code += m.code; }
        check(p.ok && !files.empty(), tag + " the package compiles (" + firstErr(p) + ")");
        std::string missing;
        for (const char* type : {"Set", "Queue", "Fixed", "Rounding", "Encoding", "BinaryReader", "BinaryWriter", "MetaMember", "MetaGroup"})
            if (!has(code, std::string("class ") + type) && !has(code, std::string("enum ") + type) && !has(code, std::string("Rounding = "))) missing += std::string(" ") + type;
        check(missing.empty(), tag + " the package has every std type; missing:" + missing);
        check(has(code, "sortWith") && !has(code, "mapNotNull") && !has(code, "readText") && !has(code, "codePage(") && !has(code, "cp1252"),
              tag + " the package has the functions its types call, and no others");
        if (name == "csharp")
            check(files.size() == 1 && has(files["PolyglotStd"], "namespace MintPlayer.Polyglot.Std;") && has(code, "public abstract record Option<T>") &&
                      has(code, "public class Set<T>") && has(code, "internal static partial class PolyglotStd"), tag + " the package is one file with public types and internal helpers");
        else {
            check(files.count("collections") && files.count("money") && !files.count("io") && !files.count("math"), tag + " the package has a file per std module that declares a type");
            if (name == "php") check(has(files["collections"], "namespace MintPlayer\\Polyglot\\Std;"), tag + " the package has its own namespace");
        }
    }
}

// #129 (D8, D17): an error inside a library's body is not the user's; a library emits every attribute.
void c6LibraryRules() {
    const std::string lib = "/libs/circuits/";
    auto config = [&] {
        LibConfig l;
        l.sourceRoot = "/app";
        l.externalModule = [lib](const std::string&, const std::string& origin) -> std::optional<ExternalModule> {
            if (origin.rfind(lib, 0) != 0) return std::nullopt;
            return ExternalModule{"circuits", "circuits", origin.substr(lib.size(), origin.size() - lib.size() - 3), "/libs/circuits", {}};
        };
        return l;
    };
    const std::string part = "import { Part, twice, len2 } from \"circuits/part\"\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        const std::string tag = std::string("P47 D8: on ") + t;
        TwoRootResolver res;
        res.files[lib + "part.pg"] =
            "class Part {\n  let size: i32 = \"wide\"\n  fn load(): f64 => missing(1)\n  fn wide(): bool {\n    let x: i32 = \"a\"\n  }\n}\n"
            "fn twice(p: Part): f64 {\n  let y: string = 3\n  return p.gone() * 2.0\n}\nextension fn string.len2(): i32 => this.nothing\n";
        EmitResult r = compile(part + "class Bulb : Part {\n}\nfn f(): f64 => twice(Bulb()) + Part().load()\nfn g(): i32 => \"a\".len2()\n", findTarget(t), &res, config(), "/app/main.pg");
        check(r.ok, tag + " errors inside a library's bodies do not stop a project that uses it (" + firstErr(r) + ")");
        r = compile(part + "fn f(): f64 => missing(1)\n", findTarget(t), &res, config(), "/app/main.pg");
        check(!r.ok && r.diagnostics.size() == 1, tag + " the project's own errors are reported, and only those");
        r = compile(part + "fn f(p: Part): string => p.load()\n", findTarget(t), &res, config(), "/app/main.pg");
        check(!r.ok, tag + " the library's signatures are checked");
        res.files[lib + "part.pg"] = "class Part {\n  fn load(x: Gone): f64 => 1.0\n}\nfn twice(p: Part): f64 => 2.0\nextension fn string.len2(): i32 => 1\n";
        r = compile(part + "fn f(p: Part): f64 => twice(p)\n", findTarget(t), &res, config(), "/app/main.pg");
        check(!r.ok, tag + " an error in a library's signature is reported");
    }
    const std::string attribute = "attribute Label(text: string)\nfn f(): i32 => 1\n";
    for (const char* t : {"csharp", "typescript", "python", "php"}) {
        LibConfig l;
        const EmitResult app = compile(attribute, findTarget(t), nullptr, l, "/app/main.pg");
        l.library = true;
        const EmitResult library = compile(attribute, findTarget(t), nullptr, l, "/app/main.pg");
        check(app.ok && library.ok && !has(app.code, "Label") && has(library.code, "Label"),
              std::string("P47 D17: on ") + t + " a library emits an attribute that it does not query, an application does not");
    }
}

} // namespace

void run_p47() {
    std::cout << "\n[P47 #129 the rules for a library]\n";
    c6LibraryRules();
    std::cout << "\n[P47 #129 the shared std package]\n";
    d1StdPackage();
    std::cout << "\n[P47 #129 finding libraries]\n";
    c5FindLibraries();
    std::cout << "\n[P47 #129 the import rule]\n";
    c3ImportRule();
    std::cout << "\n[P47 #129 modules of another library]\n";
    c2ExternalModules();
    std::cout << "\n[P47 #129 the library format]\n";
    c1LibraryFormat();
    std::cout << "\n[P47 #131 imports name only what a module emits]\n";
    a1UnexportedImports();
}
