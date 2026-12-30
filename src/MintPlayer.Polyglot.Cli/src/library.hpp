#pragma once
// P47 (issue #129): the Polyglot library format. PRD docs/prd/issue-129-131-batch/ (D5, D6, D9, D10, D25, D26).
//
// A published package (NuGet, npm, pip, Composer) holds a `polyglot/` folder: the library's complete .pg sources and
// `polyglot-library.json`, which this header reads, writes and checks. The generated code next to it is what runs; the
// folder is what the compiler reads to type-check a project that uses the library.
//
//   {
//     "formatVersion": 1,
//     "name": "circuits",                       // the first part of an import: "circuits/part"
//     "version": "1.2.0",
//     "polyglot": "0.13.0",                     // the Polyglot version that packed it (informative)
//     "sourceHash": "sha512-…",                 // over every .pg file, see librarySourceHash
//     "lib": ["math"],                          // the ambient std modules its sources rely on
//     "packages": {                             // per target the library is published for
//       "csharp": { "package": "MintPlayer.Circuits", "options": { "namespace": "MintPlayer.Circuits" } }
//     },
//     "libraries": ["other"]                    // the libraries its sources import
//   }
//
// Targets are keys here, never compared by name: what a target does with its package and options is manifest data.

#include <algorithm>
#include <cctype>
#include <filesystem>
#include <map>
#include <string>
#include <utility>
#include <vector>

#include "mintplayer/polyglot/json.hpp"

#include "pgconfig.hpp" // readFile
#include "sha.hpp"

namespace mintplayer::polyglot::cli {

inline constexpr const char* kLibraryFolder = "polyglot";
inline constexpr const char* kLibraryManifest = "polyglot-library.json";
inline constexpr int kLibraryFormatVersion = 1;

struct LibraryPackage {
    std::string package;                        // the package's name in that target's registry
    std::map<std::string, std::string> options; // the target options its code was generated with
    bool operator==(const LibraryPackage& o) const { return package == o.package && options == o.options; }
};

struct PolyglotLibrary {
    std::string name;
    std::string version;
    std::string polyglot;
    std::string sourceHash;
    std::vector<std::string> lib;
    std::map<std::string, LibraryPackage> packages; // target -> package
    std::vector<std::string> libraries;
    std::filesystem::path dir; // the `polyglot/` folder it was read from: the root of its modules
};

// `"circuits/geo/shapes"` -> {"circuits", "geo/shapes"}, `"@mintplayer/circuits/part"` -> {"@mintplayer/circuits", "part"}
// (D25, D26). False for a relative path, a std module, and a path that names no module of a library.
inline bool splitLibraryImport(const std::string& spec, std::string& library, std::string& module) {
    if (spec.empty() || spec[0] == '.' || spec == "std" || spec.rfind("std.", 0) == 0) return false;
    std::size_t slash = spec.find('/');
    if (spec[0] == '@' && slash != std::string::npos) slash = spec.find('/', slash + 1);
    if (slash == std::string::npos || slash + 1 >= spec.size() || !isLibraryName(spec.substr(0, slash))) return false;
    // A module path stays inside the library: no empty, `.` or `..` segment.
    const std::string rest = spec.substr(slash + 1);
    for (std::size_t from = 0; from <= rest.size();) {
        const std::size_t to = std::min(rest.find('/', from), rest.size());
        const std::string part = rest.substr(from, to - from);
        if (part.empty() || part == "." || part == ".." || part.find_first_of("\\:") != std::string::npos) return false;
        from = to + 1;
    }
    library = spec.substr(0, slash);
    module = rest;
    return true;
}

// Every .pg file under `root`, as sorted `/`-separated relative paths. Links are not followed.
inline bool librarySources(const std::filesystem::path& root, std::vector<std::string>& out, std::string& err) {
    namespace fs = std::filesystem;
    out.clear();
    std::error_code ec;
    fs::recursive_directory_iterator it(root, ec);
    if (ec) { err = "cannot read the folder '" + root.string() + "': " + ec.message(); return false; }
    while (it != fs::recursive_directory_iterator()) {
        std::error_code type;
        if (it->is_regular_file(type) && !it->is_symlink(type) && it->path().extension() == ".pg")
            out.push_back(it->path().lexically_relative(root).generic_string());
        it.increment(ec);
        if (ec) { err = "cannot read the folder '" + root.string() + "': " + ec.message(); return false; }
    }
    std::sort(out.begin(), out.end());
    return true;
}

// The identity of a library's sources (D9). Each file adds its path, its size and its text with LF line ends: the NuGet
// package may be packed on Windows and the npm one on Linux from the same commit, and those must be equal.
inline bool librarySourceHash(const std::filesystem::path& root, std::string& hash, std::string& err) {
    std::vector<std::string> files;
    if (!librarySources(root, files, err)) return false;
    if (files.empty()) { err = "no .pg file under '" + root.string() + "'"; return false; }
    std::string all;
    for (const std::string& f : files) {
        std::string raw, text;
        if (!readFile(root / f, raw)) { err = "cannot read '" + (root / f).string() + "'"; return false; }
        text.reserve(raw.size());
        for (std::size_t i = 0; i < raw.size(); ++i)
            if (raw[i] != '\r' || i + 1 >= raw.size() || raw[i + 1] != '\n') text += raw[i];
        all += f + '\n' + std::to_string(text.size()) + '\n' + text;
    }
    hash = sriSha512(all);
    return true;
}

inline std::string printLibraryManifest(const PolyglotLibrary& l) {
    auto list = [](const std::vector<std::string>& xs) {
        std::string s = "[";
        for (const auto& x : xs) { if (s.size() > 1) s += ", "; s += json::quote(x); }
        return s + "]";
    };
    std::string out = "{\n  \"formatVersion\": " + std::to_string(kLibraryFormatVersion) + ",\n";
    out += "  \"name\": " + json::quote(l.name) + ",\n  \"version\": " + json::quote(l.version) + ",\n";
    out += "  \"polyglot\": " + json::quote(l.polyglot) + ",\n  \"sourceHash\": " + json::quote(l.sourceHash) + ",\n";
    out += "  \"lib\": " + list(l.lib) + ",\n  \"packages\": {";
    bool first = true;
    for (const auto& [target, p] : l.packages) {
        out += std::string(first ? "\n" : ",\n") + "    " + json::quote(target) + ": { \"package\": " + json::quote(p.package) + ", \"options\": {";
        first = false;
        bool firstOption = true;
        for (const auto& [k, v] : p.options) {
            out += std::string(firstOption ? " " : ", ") + json::quote(k) + ": " + json::quote(v);
            firstOption = false;
        }
        out += firstOption ? "} }" : " } }";
    }
    out += std::string(first ? "}" : "\n  }") + ",\n  \"libraries\": " + list(l.libraries) + "\n}\n";
    return out;
}

// Unknown keys are accepted: a later Polyglot may add some without breaking this one. A change that an older reader
// would misunderstand raises `formatVersion`, which this one refuses.
inline bool parseLibraryManifest(const std::string& text, const std::string& where, PolyglotLibrary& out, std::string& err) {
    using K = json::Value::Kind;
    std::string jsonErr;
    const json::Value v = json::parse(text, jsonErr);
    auto fail = [&](const std::string& m) { err = where + ": " + m; return false; };
    if (!jsonErr.empty()) return fail("malformed JSON: " + jsonErr);
    if (v.kind != K::Object) return fail("the document must be a JSON object");
    if (v["formatVersion"].kind != K::Number) return fail("\"formatVersion\" is missing");
    if (v["formatVersion"].asInt() != kLibraryFormatVersion)
        return fail("format version " + std::to_string(v["formatVersion"].asInt()) + " is not supported (this Polyglot reads version " +
                    std::to_string(kLibraryFormatVersion) + "); update Polyglot");
    PolyglotLibrary l;
    for (auto [key, dst] : {std::pair<const char*, std::string*>{"name", &l.name}, {"version", &l.version},
                            {"polyglot", &l.polyglot}, {"sourceHash", &l.sourceHash}}) {
        if (v[key].kind != K::String || v[key].asString().empty()) return fail("\"" + std::string(key) + "\" must be a non-empty string");
        *dst = v[key].asString();
    }
    if (!isLibraryName(l.name)) return fail("'" + l.name + "' is not a library name");
    for (auto [key, dst] : {std::pair<const char*, std::vector<std::string>*>{"lib", &l.lib}, {"libraries", &l.libraries}}) {
        if (v[key].isNull()) continue;
        if (v[key].kind != K::Array) return fail("\"" + std::string(key) + "\" must be an array of strings");
        for (const auto& e : v[key].items()) {
            if (e.kind != K::String) return fail("\"" + std::string(key) + "\" must be an array of strings");
            dst->push_back(e.asString());
        }
    }
    if (v["packages"].kind != K::Object) return fail("\"packages\" must be an object of target -> package");
    for (const auto& [target, p] : v["packages"].members) {
        if (p["package"].kind != K::String || p["package"].asString().empty()) return fail("packages." + target + " names no \"package\"");
        LibraryPackage& dst = l.packages[target];
        dst.package = p["package"].asString();
        for (const auto& [k, o] : p["options"].members) {
            if (o.kind != K::String) return fail("packages." + target + ".options." + k + " must be a string");
            dst.options[k] = o.asString();
        }
    }
    out = std::move(l);
    return true;
}

// Reads the `polyglot/` folder `dir` of an installed package. The sources must be the ones that were packed: a changed or
// missing file would type-check against something other than the code that runs.
inline bool loadLibrary(const std::filesystem::path& dir, PolyglotLibrary& out, std::string& err) {
    std::string text, hash;
    const std::filesystem::path file = dir / kLibraryManifest;
    if (!readFile(file, text)) { err = "cannot read '" + file.string() + "'"; return false; }
    PolyglotLibrary l;
    if (!parseLibraryManifest(text, file.string(), l, err)) return false;
    if (!librarySourceHash(dir, hash, err)) { err = "library '" + l.name + "': " + err; return false; }
    if (hash != l.sourceHash) {
        err = "library '" + l.name + "' " + l.version + " in '" + dir.string() + "' was changed after it was packed (its sources do "
              "not match \"sourceHash\"); reinstall the package";
        return false;
    }
    l.dir = dir;
    out = std::move(l);
    return true;
}

// Adds an installed library to the ones found so far (D9, D26). The same library found twice, as when a project has its
// npm and its pip package, is one library; anything else under one name stops the build and names both folders.
inline bool addLibrary(std::map<std::string, PolyglotLibrary>& found, PolyglotLibrary l, std::string& err) {
    const auto [it, added] = found.emplace(l.name, l);
    if (added || it->second.sourceHash == l.sourceHash) return true;
    const PolyglotLibrary& a = it->second;
    const std::string both = "'" + a.dir.string() + "' (" + a.version + ") and '" + l.dir.string() + "' (" + l.version + ")";
    err = a.packages == l.packages
              ? "two installed packages of library '" + l.name + "' have different sources: " + both + "; install the same version of both"
              : "two different libraries are called '" + l.name + "': " + both;
    return false;
}

// Writes the `polyglot/` folder `dir` (D6): `files` (path inside the library -> text) and the manifest of `l`, whose hash is
// computed here. A folder this function did not write is never touched: it may hold somebody's sources. The manifest goes
// first and comes back last, so an interrupted run leaves no folder that reads as a library.
inline bool writeLibrary(const std::filesystem::path& dir, const std::map<std::string, std::string>& files, PolyglotLibrary l,
                         std::string& err) {
    namespace fs = std::filesystem;
    std::error_code ec;
    if (fs::exists(dir, ec)) {
        if (fs::exists(dir / kLibraryManifest, ec)) {
            std::vector<std::string> old;
            if (!librarySources(dir, old, err)) return false;
            old.insert(old.begin(), kLibraryManifest);
            for (const auto& f : old)
                if (!fs::remove(dir / f, ec) || ec) { err = "cannot delete '" + (dir / f).string() + "'"; return false; }
        } else if (!fs::is_directory(dir, ec) || !fs::is_empty(dir, ec)) {
            err = "'" + dir.string() + "' exists and is not a packed library, so it is not overwritten; delete it or name another folder with --out";
            return false;
        }
    }
    for (const auto& [file, text] : files)
        if (!writeFile(dir / file, text)) { err = "cannot write '" + (dir / file).string() + "'"; return false; }
    if (!librarySourceHash(dir, l.sourceHash, err)) return false;
    if (!writeFile(dir / kLibraryManifest, printLibraryManifest(l))) { err = "cannot write '" + (dir / kLibraryManifest).string() + "'"; return false; }
    PolyglotLibrary back; // what a project that uses the library will do
    return loadLibrary(dir, back, err);
}

} // namespace mintplayer::polyglot::cli
