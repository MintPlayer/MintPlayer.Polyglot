// Finds the file of an imported `.pg` module (P47 D25, issue #129). A specifier that starts with `./` or `../` is a file,
// relative to the importing file. Anything else names a module of a Polyglot library. (`std.*` never gets here: the Core
// serves it from its embedded registry first.)
#pragma once

#include <algorithm>
#include <filesystem>
#include <optional>
#include <string>
#include <utility>

#include "librarysearch.hpp"
#include "mintplayer/polyglot/polyglot.hpp"
#include "pgconfig.hpp"

namespace mintplayer::polyglot::cli {

inline bool isRelativeSpecifier(const std::string& spec) { return spec.rfind("./", 0) == 0 || spec.rfind("../", 0) == 0; }

class FileModuleResolver : public ModuleResolver {
public:
    // `entryDir`: the folder of the module that has no canonical path of its own (the entry of a compile).
    // `libraries`: the installed Polyglot libraries; null = none.
    explicit FileModuleResolver(std::filesystem::path entryDir, std::shared_ptr<LibraryFinder> libraries = nullptr)
        : entryDir_(std::move(entryDir)), libraries_(std::move(libraries)) {}

    std::optional<std::string> locate(const std::string& spec, const std::string& importer) override {
        std::string why;
        const std::optional<std::filesystem::path> file =
            isRelativeSpecifier(spec) ? candidate(spec, importer) : libraryModule(spec, importer, why);
        std::error_code ec;
        if (!file || !std::filesystem::is_regular_file(*file, ec)) return std::nullopt;
        const std::filesystem::path canon = std::filesystem::weakly_canonical(*file, ec);
        return (ec ? *file : canon).string();
    }

    std::optional<std::string> read(const std::string& canonicalPath) override {
        std::string src;
        if (!readFile(std::filesystem::path(canonicalPath), src)) return std::nullopt;
        return src;
    }

    // P47 D27: why a specifier found nothing. Before P47 `"geo.shapes"` and `"geo/shapes"` meant a file under the root, so
    // when such a file exists the message gives the relative path to write.
    std::string explain(const std::string& spec, const std::string& importer) override {
        if (spec.empty() || isRelativeSpecifier(spec)) return {};
        namespace fs = std::filesystem;
        std::string dotted = spec;
        std::replace(dotted.begin(), dotted.end(), '.', '/');
        const fs::path base = fs::absolute(baseOf(importer)).lexically_normal();
        std::error_code ec;
        for (fs::path d = base;; d = d.parent_path()) {
            for (const std::string& form : {spec, dotted}) {
                const fs::path file = (d / (form + ".pg")).lexically_normal();
                if (!fs::is_regular_file(file, ec)) continue;
                std::string rel = file.lexically_relative(base).generic_string();
                if (rel.empty()) continue; // another drive
                rel.resize(rel.size() - 3); // ".pg"
                if (rel.rfind("../", 0) != 0) rel = "./" + rel;
                return "a file is imported by its relative path: write \"" + rel + "\"";
            }
            if (fs::exists(d / "pgconfig.json", ec) || !d.has_parent_path() || d.parent_path() == d) break;
        }
        std::string library, module;
        if (!splitLibraryImport(spec, library, module))
            return "a path that does not start with './' or '../' names a module of a Polyglot library, "
                   "such as \"circuits/part\" or \"@mintplayer/circuits/part\"";
        std::string why;
        if (libraryModule(spec, importer, why)) return "library '" + library + "' has no module '" + module + "'";
        return why;
    }

    std::vector<std::string> implicitImports(const std::string& canonicalPath) override {
        std::vector<std::string> out;
        if (const PolyglotLibrary* l = libraries_ ? libraries_->owner(canonicalPath) : nullptr)
            for (const auto& name : l->lib) out.push_back(name.find('.') != std::string::npos ? name : "std." + name);
        return out;
    }

    // The file this resolver WOULD load for a relative specifier, for watch mode: it also polls the files of unresolved
    // imports, so creating the missing file triggers the rebuild users expect. No value for a library's module.
    std::optional<std::filesystem::path> candidate(const std::string& spec, const std::string& importer) const {
        if (!isRelativeSpecifier(spec)) return std::nullopt;
        return (baseOf(importer) / (spec + ".pg")).lexically_normal();
    }

private:
    std::filesystem::path baseOf(const std::string& importer) const {
        return importer.empty() ? entryDir_ : std::filesystem::path(importer).parent_path();
    }
    // Where the module `spec` of an installed library is, or would be. No value, with the reason: there is no such library.
    std::optional<std::filesystem::path> libraryModule(const std::string& spec, const std::string& importer, std::string& why) const {
        std::string library, module;
        if (!splitLibraryImport(spec, library, module)) return std::nullopt;
        if (!libraries_) { why = "no Polyglot library '" + library + "' was found"; return std::nullopt; }
        const PolyglotLibrary* l = libraries_->find(library, importer, why);
        if (!l) return std::nullopt;
        return l->dir / (module + ".pg");
    }
    std::filesystem::path entryDir_;
    std::shared_ptr<LibraryFinder> libraries_;
};

} // namespace mintplayer::polyglot::cli
