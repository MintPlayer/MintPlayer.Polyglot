// Finds the installed Polyglot libraries (P47 D11, issue #129). A package that holds `polyglot/polyglot-library.json` is one.
// The places are data on the disk only: no node, python, composer or dotnet is started.
//
//   node_modules/<package>, node_modules/@<scope>/<package>      npm, from the project's folder upwards
//   vendor/<vendor>/<package>                                    Composer, the same
//   .venv or venv, else VIRTUAL_ENV / CONDA_PREFIX               pip: <package> in its site-packages (spike S11)
//   obj/project.assets.json                                      NuGet: the packages of the last restore, and the referenced
//                                                                projects, whose build packs into their obj folder
//   `libraries` in pgconfig.json, and --library                  a folder by hand, or a project.assets.json. MSBuild passes
//                                                                the exact ones of its build, so a stale obj folder never counts
//
// Nothing is searched until an import names a library.
#pragma once

#include <algorithm>
#include <cstdlib>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

#include "library.hpp"
#include "mintplayer/polyglot/backend.hpp"
#include "mintplayer/polyglot/polyglot.hpp"

namespace mintplayer::polyglot::cli {

inline constexpr const char* kNugetAssets = "project.assets.json";
inline constexpr const char* kProjectLibraryFolder = "polyglot-library"; // under obj/, see MintPlayer.Polyglot.MSBuild.targets

class LibraryFinder {
public:
    // `from`: the project's folder. `given`: folders named by hand, each a package or its `polyglot/` folder.
    explicit LibraryFinder(std::filesystem::path from, std::vector<std::filesystem::path> given = {})
        : from_(absolute(from)), given_(std::move(given)) {
        std::error_code ec;
        for (const auto& g : given_)
            if (g.filename() != kNugetAssets && !std::filesystem::exists(g / kLibraryManifest, ec) && !std::filesystem::exists(g / kLibraryFolder / kLibraryManifest, ec))
                broken_.push_back("the given folder '" + g.string() + "' has no " + kLibraryManifest);
    }

    // The library `name`, for an import in the file `importer` (a canonical path; "" = the project). A library's own
    // imports are looked up from its package first, as Node does. Null with a reason when there is none, and when two
    // installed packages of it disagree (D9, D26): the project would type-check against one and run the other.
    const PolyglotLibrary* find(const std::string& name, const std::string& importer, std::string& err) {
        std::vector<std::filesystem::path> starts;
        if (const PolyglotLibrary* own = owner(importer)) {
            if (own->name == name) return own;
            starts.push_back(own->dir.parent_path());
        }
        starts.push_back(from_);
        const auto key = std::make_pair(name, starts.front().string());
        if (const auto hit = done_.find(key); hit != done_.end()) return &loaded_.at(hit->second);

        std::vector<std::filesystem::path> dirs;
        for (const auto& g : given_)
            if (g.filename() == kNugetAssets) match(name, nugetLibraries(g, false), dirs);
            else match(name, {g, g / kLibraryFolder}, dirs);
        const bool given = !dirs.empty();
        for (const Place place : {Place::Node, Place::Vendor, Place::Python})
            for (const auto& start : starts)
                if (searchUp(name, place, start, dirs)) break;
        for (const auto& start : starts)
            if (given || searchUp(name, Place::Nuget, start, dirs)) break;
        if (dirs.empty()) {
            err = "no Polyglot library '" + name + "' was found in node_modules, vendor, the Python environment or the restored NuGet packages of '" +
                  starts.back().string() + "', or among the given libraries";
            for (const auto& b : broken_) err += "; " + b;
            return nullptr;
        }
        for (const auto& dir : dirs) {
            PolyglotLibrary l;
            if (!loadOnce(dir, l, err) || !addLibrary(loaded_, std::move(l), err)) return nullptr;
        }
        done_[key] = name;
        return &loaded_.at(name);
    }

    // The library that the file `canon` belongs to; null for a file of the project.
    const PolyglotLibrary* owner(const std::string& canon) const {
        if (canon.empty()) return nullptr;
        const std::string file = std::filesystem::path(canon).generic_string();
        for (const auto& [name, l] : loaded_) {
            const std::string root = l.dir.generic_string() + "/";
            if (file.size() > root.size() && file.compare(0, root.size(), root) == 0) return &l;
        }
        return nullptr;
    }

    // The libraries that imports have named so far.
    const std::map<std::string, PolyglotLibrary>& loaded() const { return loaded_; }

private:
    enum class Place { Node, Vendor, Python, Nuget };
    using Path = std::filesystem::path;

    static Path absolute(const Path& p) {
        std::error_code ec;
        const Path canon = std::filesystem::weakly_canonical(std::filesystem::absolute(p, ec), ec);
        return ec ? p : canon;
    }

    bool loadOnce(const Path& dir, PolyglotLibrary& out, std::string& err) {
        for (const auto& [name, l] : loaded_)
            if (l.dir == dir) { out = l; return true; }
        return loadLibrary(dir, out, err);
    }

    // The nearest folder that has the library decides, per place: an npm package hides one further up.
    bool searchUp(const std::string& name, Place place, const Path& start, std::vector<Path>& dirs) {
        for (Path d = start;; d = d.parent_path()) {
            if (match(name, packagesIn(place, d), dirs)) return true;
            if (!d.has_parent_path() || d.parent_path() == d) break;
        }
        if (place != Place::Python) return false;
        for (const char* var : {"VIRTUAL_ENV", "CONDA_PREFIX"})
            if (const std::string env = envVar(var); !env.empty())
                if (match(name, sitePackages(Path(env)), dirs)) return true;
        return false;
    }

    bool match(const std::string& name, const std::vector<Path>& candidates, std::vector<Path>& dirs) {
        bool any = false;
        for (const auto& c : candidates)
            if (nameOf(c) == name) {
                const Path dir = absolute(c);
                any = true;
                if (std::find(dirs.begin(), dirs.end(), dir) == dirs.end()) dirs.push_back(dir);
            }
        return any;
    }

    // The library name in a `polyglot/` folder; "" = there is none. A manifest that cannot be read is remembered: it may be
    // the library that is not found.
    const std::string& nameOf(const Path& dir) {
        const auto [it, added] = names_.emplace(dir.string(), std::string());
        std::string text, err;
        if (!added || !readFile(dir / kLibraryManifest, text)) return it->second;
        PolyglotLibrary l;
        if (parseLibraryManifest(text, (dir / kLibraryManifest).string(), l, err)) it->second = l.name;
        else broken_.push_back(err);
        return it->second;
    }

    static std::vector<Path> children(const Path& dir) {
        std::vector<Path> out;
        std::error_code ec;
        for (std::filesystem::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec)) {
            std::error_code type;
            if (it->is_directory(type)) out.push_back(it->path()); // follows a link: pnpm and workspaces use them
        }
        return out;
    }

    // Every `polyglot/` folder of the packages installed in `d` itself. Listed once per folder.
    const std::vector<Path>& packagesIn(Place place, const Path& d) {
        const auto [it, added] = listed_.emplace(std::make_pair(static_cast<int>(place), d.string()), std::vector<Path>());
        std::vector<Path>& out = it->second;
        if (!added) return out;
        if (place == Place::Nuget) return out = nugetLibraries(d / "obj" / kNugetAssets, true);
        if (place == Place::Python) {
            std::error_code ec;
            for (const char* env : {".venv", "venv"})
                if (std::filesystem::exists(d / env / "pyvenv.cfg", ec))
                    for (Path& p : sitePackages(d / env)) out.push_back(std::move(p));
            return out;
        }
        for (const Path& p : children(d / (place == Place::Node ? "node_modules" : "vendor"))) {
            const bool nested = place == Place::Vendor || p.filename().string().rfind("@", 0) == 0;
            if (!nested) add(p, out);
            else for (const Path& q : children(p)) add(q, out);
        }
        return out;
    }

    // `Lib/site-packages` on Windows, `lib/python3.x/site-packages` elsewhere. A folder without `__init__.py` may be a
    // namespace package (`mintplayer/circuits`), so its folders are packages too.
    static std::vector<Path> sitePackages(const Path& env) {
        std::vector<Path> sites = {env / "Lib" / "site-packages"};
        for (const Path& p : children(env / "lib"))
            if (p.filename().string().rfind("python", 0) == 0) sites.push_back(p / "site-packages");
        std::vector<Path> out;
        for (const Path& site : sites)
            for (const Path& p : children(site)) {
                std::error_code ec;
                if (p.extension() == ".dist-info") continue;
                add(p, out);
                if (!std::filesystem::exists(p / "__init__.py", ec))
                    for (const Path& q : children(p)) add(q, out);
            }
        return out;
    }

    // The libraries that a restore listed. A package names its files, so nothing is searched on the disk. A referenced project
    // has one packed folder per configuration and framework under its obj/; the newest is the one that was built last.
    const std::vector<Path>& nugetLibraries(const Path& assets, bool projects) {
        const auto [it, added] = nuget_.emplace(std::make_pair(assets.string(), projects), std::vector<Path>());
        std::vector<Path>& out = it->second;
        std::string text, jsonErr;
        if (!added || !readFile(assets, text)) return out;
        const json::Value v = json::parse(text, jsonErr);
        if (!jsonErr.empty()) {
            broken_.push_back("'" + assets.string() + "' cannot be read: " + jsonErr);
            return out;
        }
        const Path project = utf8Path(v["project"]["restore"]["projectPath"].asString());
        for (const auto& [id, l] : v["libraries"].members) {
            const Path at = utf8Path(l["path"].asString());
            if (l["type"].asString() == "package") {
                const auto& files = l["files"].items();
                const std::string manifest = std::string(kLibraryFolder) + "/" + kLibraryManifest;
                if (std::any_of(files.begin(), files.end(), [&](const json::Value& f) { return f.asString() == manifest; }))
                    for (const auto& [folder, unused] : v["packageFolders"].members) add(utf8Path(folder) / at, out);
            } else if (projects && l["type"].asString() == "project" && !project.empty()) {
                std::error_code ec;
                std::filesystem::file_time_type newest{};
                Path best;
                std::filesystem::recursive_directory_iterator f((project.parent_path() / at).lexically_normal().parent_path() / "obj", ec), end;
                for (; !ec && f != end; f.increment(ec)) {
                    std::error_code fe;
                    if (!f->is_directory(fe)) continue;
                    const bool found = f->path().filename() == kProjectLibraryFolder;
                    if (found || f.depth() >= 3) f.disable_recursion_pending(); // obj/<configuration>/<framework>[/<runtime>]
                    const auto time = std::filesystem::last_write_time(f->path() / kLibraryManifest, fe);
                    if (found && !fe && (best.empty() || time > newest)) { best = f->path(); newest = time; }
                }
                if (!best.empty()) out.push_back(best);
            }
        }
        return out;
    }

    static Path utf8Path(const std::string& s) { return Path(std::u8string(s.begin(), s.end())); }

    static void add(const Path& package, std::vector<Path>& out) {
        std::error_code ec;
        if (std::filesystem::exists(package / kLibraryFolder / kLibraryManifest, ec)) out.push_back(package / kLibraryFolder);
    }

    Path from_;
    std::vector<Path> given_;
    std::map<std::string, PolyglotLibrary> loaded_;               // by name
    std::map<std::pair<std::string, std::string>, std::string> done_; // (name, start folder) -> name
    std::map<std::pair<int, std::string>, std::vector<Path>> listed_;
    std::map<std::pair<std::string, bool>, std::vector<Path>> nuget_; // (project.assets.json, with projects) -> folders
    std::map<std::string, std::string> names_; // `polyglot/` folder -> library name
    std::vector<std::string> broken_;
};

// Tells the compiler which modules belong to an installed library (LibConfig::externalModule). An `application` generates a
// library's modules itself for a language the library is not published for (P47 D14). A library may not: its users would
// get that code twice, as two different types. Nor may a target whose modules link as one assembly (C#).
inline std::function<std::optional<ExternalModule>(const std::string&, const std::string&)>
externalModules(std::shared_ptr<LibraryFinder> libraries, bool application) {
    return [libraries, application](const std::string& target, const std::string& origin) -> std::optional<ExternalModule> {
        const PolyglotLibrary* l = libraries->owner(origin);
        if (!l) return std::nullopt;
        ExternalModule x;
        x.library = l->name;
        x.sourceRoot = l->dir.string();
        x.module = std::filesystem::path(origin).lexically_relative(l->dir).replace_extension().generic_string();
        if (const auto p = l->packages.find(target); p != l->packages.end()) {
            x.importRoot = p->second.package;
            x.options = p->second.options;
        } else if (application) {
            const BackendHandle h = findTarget(target);
            x.generate = h.ok() && !h.backend()->linksWithoutImports();
        }
        return x;
    };
}

} // namespace mintplayer::polyglot::cli
