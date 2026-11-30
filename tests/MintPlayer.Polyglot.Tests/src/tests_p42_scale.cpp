// P42 (issue #83) slice 8 (R8; D16, D17): the scale fixes, checked in process. The 800-module timings are the CI
// `scale / *` legs' job (tests/scale/); these tests pin what the fixes must not change and the one each one promises:
//   T8.4  each module is read once per root, however many importers it has (the resolver's locate/read split).
//   T8.5  the parse cache shares nothing mutable (a second compile gives the same output), a hit carries the new
//         compile's file ids (diagnostics and origin lines name the right module), and an edit invalidates.
//   T8.6  a generated 30-module, 3-top project gives byte-identical output cold and warm, with and without the
//         emit-skip (LibConfig::moduleProduced), and a module shared by two roots is the same file from both.
// The per-file closure index these fixes replaced is deleted (no compatibility path), so T8.6 compares against
// what P41 D4 already promises: identical bytes for a module whatever root or order produced it.

#include "test_support.hpp"

#include <map>
#include <set>
#include <string>
#include <vector>

#include "mintplayer/polyglot/parse_cache.hpp"

namespace {

constexpr int kModules = 30;

// Module K imports up to three lower modules and uses a class, a function and an enum from each, so every file has
// real cross-module references (the per-root index answers them) and the closure overlaps between the roots.
std::vector<int> depsOf(int k) {
    std::vector<int> d;
    for (int step : {1, 3, 7})
        if (k - step >= 0) d.push_back(k - step);
    return d;
}

std::string moduleSource(int k) {
    const std::string K = std::to_string(k);
    std::string s;
    for (int d : depsOf(k)) {
        const std::string D = std::to_string(d);
        s += "import { Box" + D + ", f" + D + ", Tag" + D + " } from \"./m" + D + "\"\n";
    }
    s += "\nenum Tag" + K + " { First, Second }\n\n";
    s += "class Box" + K + " {\n  var v: i32\n  constructor(v: i32) { this.v = v }\n  fn get(): i32 => this.v + " + K + "\n}\n\n";
    s += "fn f" + K + "(x: i32): i32 {\n  var t = x\n";
    for (int d : depsOf(k)) {
        const std::string D = std::to_string(d);
        s += "  t += Box" + D + "(x).get() + f" + D + "(x)\n";
        s += "  var g" + D + " = Tag" + D + ".First\n";
        s += "  if x > " + D + " { g" + D + " = Tag" + D + ".Second }\n";
        s += "  if g" + D + " == Tag" + D + ".Second { t += 1 }\n";
    }
    s += "  return t\n}\n";
    return s;
}

std::map<std::string, std::string> projectModules() {
    std::map<std::string, std::string> m;
    for (int k = 0; k < kModules; ++k) m["./m" + std::to_string(k)] = moduleSource(k);
    return m;
}

// The three roots overlap (m29's closure holds m28's, m15 sits in both) and reach shared modules in different orders,
// so a module gets a different file id in each root.
const std::vector<std::pair<std::string, std::string>>& tops() {
    static const std::vector<std::pair<std::string, std::string>> t = {
        {"/w/src/top0.pg", "import { f29 } from \"./m29\"\nimport { f10 } from \"./m10\"\nfn run0(): i32 => f29(1) + f10(2)\n"},
        {"/w/src/top1.pg", "import { f15 } from \"./m15\"\nimport { f28 } from \"./m28\"\nfn run1(): i32 => f15(3) + f28(4)\n"},
        {"/w/src/top2.pg", "import { f5 } from \"./m5\"\nimport { f29 } from \"./m29\"\nfn run2(): i32 => f5(5) + f29(6)\n"},
    };
    return t;
}

// Every user module file of a result (std module files and the shared prelude follow their own D21 rules).
std::map<std::string, std::string> userFiles(const EmitResult& r) {
    std::map<std::string, std::string> f;
    for (const auto& m : r.modules)
        if (!m.stdModule && !m.sharedPrelude) f[m.basename] = m.code;
    return f;
}

bool sameOutput(const EmitResult& a, const EmitResult& b) {
    if (a.ok != b.ok || a.code != b.code || a.modules.size() != b.modules.size()) return false;
    for (std::size_t i = 0; i < a.modules.size(); ++i)
        if (a.modules[i].basename != b.modules[i].basename || a.modules[i].code != b.modules[i].code ||
            a.modules[i].produced != b.modules[i].produced)
            return false;
    return true;
}

// The origin lines of every file, with the file id replaced by the module it names: two compiles that number their
// files differently still compare equal when every line points at the same module and line.
std::vector<std::string> namedOrigins(const EmitResult& r) {
    std::vector<std::string> out;
    auto add = [&](const std::string& file, const std::vector<OriginRecord>& recs) {
        for (const auto& o : recs)
            out.push_back(file + ":" + std::to_string(o.outputLine) + " <- " + r.sources.canon(o.fileId) + ":" +
                          std::to_string(o.sourceLine));
    };
    add("<entry>", r.origins);
    for (const auto& m : r.modules) add(m.basename, m.origins);
    return out;
}

std::string failureNote(const EmitResult& r) {
    if (r.ok) return std::string();
    std::string s = " [compile failed:";
    for (const auto& d : r.diagnostics) s += " " + d.message + ";";
    return s + "]";
}

} // namespace

void run_p42_scale() {
    const auto modules = projectModules();

    // ---- T8.4: a module with many importers is read once per root ----
    {
        MapModuleResolver res(modules);
        const EmitResult r = compile(tops()[0].second, findTarget("typescript"), &res, LibConfig{}, tops()[0].first);
        bool once = r.ok && !res.reads().empty();
        std::string seen;
        for (const auto& [canon, n] : res.reads())
            if (n != 1) {
                once = false;
                seen += " " + canon + "x" + std::to_string(n);
            }
        // m29's closure is every module (each m(k) imports m(k-1)); m0 alone has 6 importers.
        check(once && res.reads().size() == static_cast<std::size_t>(kModules),
              "P42 T8.4: each of the 30 modules is read exactly once per root" + seen + failureNote(r));
    }

    // ---- T8.5: the parse cache ----
    {
        MapModuleResolver res(modules);
        const auto& [path, entry] = tops()[0];

        clearParseCache();
        const EmitResult cold = compile(entry, findTarget("csharp"), &res, LibConfig{}, path);
        const ParseCacheStats afterCold = parseCacheStats();
        const EmitResult warm = compile(entry, findTarget("csharp"), &res, LibConfig{}, path);
        const ParseCacheStats afterWarm = parseCacheStats();
        check(cold.ok && sameOutput(cold, warm), "P42 T8.5: a second compile in one process gives the same output" +
                                                     failureNote(cold));
        // The second compile parses nothing: the entry, the 30 modules and the std modules all hit.
        check(afterWarm.misses == afterCold.misses && afterWarm.hits >= afterCold.hits + kModules + 1,
              "P42 T8.5: the second compile is served from the cache (misses " + std::to_string(afterCold.misses) +
                  " -> " + std::to_string(afterWarm.misses) + ", hits " + std::to_string(afterCold.hits) + " -> " +
                  std::to_string(afterWarm.hits) + ")");

        // A hit carries THIS compile's file ids. top1 numbers the shared modules differently from top0, so a position
        // left with top0's id would name another module.
        for (const char* t : {"csharp", "typescript"}) {
            LibConfig lib;
            lib.originInfo = true;
            clearParseCache();
            const EmitResult fresh = compile(tops()[1].second, findTarget(t), &res, lib, tops()[1].first);
            clearParseCache();
            (void)compile(tops()[0].second, findTarget(t), &res, lib, tops()[0].first); // warms with top0's ids
            const EmitResult cached = compile(tops()[1].second, findTarget(t), &res, lib, tops()[1].first);
            const auto a = namedOrigins(fresh), b = namedOrigins(cached);
            check(fresh.ok && !a.empty() && a == b && sameOutput(fresh, cached),
                  std::string("P42 T8.5: ") + t + ": a cached module's origin lines name the same modules as a fresh parse" +
                      failureNote(fresh));
        }
        {
            // A diagnostic in a cached module points into that module, under the id this compile gave it.
            MapModuleResolver bad({{"./ok", "fn one(): i32 => 1\n"}, {"./bad", "fn wrong(): i32 => \"text\"\n"}});
            clearParseCache();
            (void)compile("import { one } from \"./ok\"\nimport { wrong } from \"./bad\"\nfn a(): i32 => one() + wrong()\n",
                          findTarget("csharp"), &bad, LibConfig{}, "/w/src/a.pg");
            const EmitResult r = compile("import { wrong } from \"./bad\"\nfn b(): i32 => wrong()\n", findTarget("csharp"),
                                         &bad, LibConfig{}, "/w/src/b.pg");
            const bool named = !r.ok && !r.diagnostics.empty() && r.sources.canon(r.diagnostics[0].pos.fileId) == "./bad" &&
                               r.diagnostics[0].pos.line == 1;
            check(named, "P42 T8.5: a type error in a cached module is reported in that module (got '" +
                             (r.diagnostics.empty() ? std::string("<none>")
                                                    : r.sources.canon(r.diagnostics[0].pos.fileId)) + "')");
        }

        // An edited module misses and replaces its entry: the next compile sees the new text.
        (void)compile(entry, findTarget("csharp"), &res, LibConfig{}, path); // the cache holds this closure again
        res.set("./m10", moduleSource(10) + "fn added10(): i32 => 10\n");
        const ParseCacheStats beforeEdit = parseCacheStats();
        const EmitResult edited = compile(entry, findTarget("csharp"), &res, LibConfig{}, path);
        const ParseCacheStats afterEdit = parseCacheStats();
        check(edited.ok && has(allCode(edited), "added10") && afterEdit.misses == beforeEdit.misses + 1,
              "P42 T8.5: an edited module is parsed again (exactly one miss) and its new text is compiled" +
                  failureNote(edited));
    }

    // ---- T8.6: cold vs warm, with and without the emit-skip, and the shared modules across roots ----
    for (const char* t : {"csharp", "typescript"}) {
        MapModuleResolver res(modules);
        const std::string tn = t;

        std::vector<EmitResult> cold, warm;
        for (const auto& [path, entry] : tops()) {
            clearParseCache();
            cold.push_back(compile(entry, findTarget(t), &res, LibConfig{}, path));
        }
        for (const auto& [path, entry] : tops()) warm.push_back(compile(entry, findTarget(t), &res, LibConfig{}, path));
        bool same = true;
        for (std::size_t i = 0; i < cold.size(); ++i) same = same && cold[i].ok && sameOutput(cold[i], warm[i]);
        check(same, "P42 T8.6: " + tn + ": the 3-top project compiles to the same bytes cold and warm" + failureNote(cold[0]));

        // P41 D4: a module two roots reach is the same file from both.
        bool shared = true;
        std::string differs;
        std::map<std::string, std::string> seen;
        for (const auto& r : cold)
            for (const auto& [base, code] : userFiles(r)) {
                const auto [it, fresh] = seen.emplace(base, code);
                if (!fresh && it->second != code) {
                    shared = false;
                    differs += " " + base;
                }
            }
        check(shared && seen.size() == static_cast<std::size_t>(kModules),
              "P42 T8.6: " + tn + ": every module reached by several roots is byte-identical from each" + differs);

        // The emit-skip: a module an earlier root produced comes back as a `produced` placeholder (no code), and every
        // other file is byte-identical to the compile without the callback.
        std::set<std::string> produced;
        LibConfig skip;
        skip.moduleProduced = [&](const std::string& origin, const std::string&) { return produced.count(origin) > 0; };
        bool skipOk = true;
        std::size_t written = 0;
        for (std::size_t i = 0; i < tops().size(); ++i) {
            const EmitResult r = compile(tops()[i].second, findTarget(t), &res, skip, tops()[i].first);
            skipOk = skipOk && r.ok && r.code == cold[i].code && r.modules.size() == cold[i].modules.size();
            for (std::size_t j = 0; skipOk && j < r.modules.size(); ++j) {
                const ModuleFile& m = r.modules[j];
                const ModuleFile& c = cold[i].modules[j];
                skipOk = m.basename == c.basename && m.sourcePath == c.sourcePath;
                if (m.produced) skipOk = skipOk && m.code.empty() && produced.count(m.sourcePath) > 0;
                else skipOk = skipOk && m.code == c.code;
            }
            for (const auto& m : r.modules)
                if (!m.stdModule && !m.sharedPrelude && !m.produced) {
                    produced.insert(m.sourcePath);
                    ++written;
                }
        }
        check(skipOk && written == static_cast<std::size_t>(kModules),
              "P42 T8.6: " + tn + ": with the emit-skip each module is emitted once across the roots, the rest unchanged (" +
                  std::to_string(written) + " emitted)");
    }
    clearParseCache();
}
