#pragma once

#include <cstddef>
#include <functional>
#include <map>
#include <memory>
#include <set>
#include <string>
#include <unordered_map>
#include <vector>

#include "mintplayer/polyglot/ir.hpp"

// P40 §0 — prelude reachability over the lowered IR.
//
// The prelude (embedded std/core/lib declarations, `originModule == ir::kPreludeOrigin`) used to be emitted
// whole into every file that carried it. This pass keeps only the prelude declarations the file's own code
// reaches, so a program that never touches `Option` or `std.io` emits neither (which is also what keeps an
// unused `process` reference out of an Angular bundle).
//
// Roots are every non-prelude declaration left in the module. Edges are every name the IR references —
// declared and resolved types (every expression's type included), callees and their mangled names, static
// receivers, constructions, union cases (a case name reaches its union), pattern constructor cases, globals —
// followed transitively through the prelude declarations reached. As a conservative BACKSTOP the opaque target
// text the IR carries (`extern(...)` code, std binding templates, extern-type spellings, attribute lines) is
// scanned for identifiers that name a prelude declaration: a third-party plugin template that spells a prelude
// name without the IR saying so still keeps it alive. A false positive only keeps a declaration; a false
// negative would fail at runtime, which is why the scan errs wide.
//
// Manifest preludes (the plugin's `preludes` text) are NOT modelled here: they are recorded by `require` while
// a kept declaration is emitted, so pruning a declaration also drops the helpers only it needed.

namespace mintplayer::polyglot {

// The prelude declaration names reachable from `m`'s non-prelude declarations, plus everything reachable from
// `forcedReach` (names reached elsewhere — the union across roots for a shared prelude file). Both a
// declaration's source name and its mangled name are reported, so the set round-trips through
// `pruneUnreachablePrelude` on a re-lowered module.
std::set<std::string> preludeReach(const ir::Module& m, const std::set<std::string>* forcedReach = nullptr);
// P43 D14(c): the same, from the declarations of the origins `inClosure` accepts only (one root's closure of a module
// compileMany lowered for several roots) — what that root's own compile computes as its reach.
std::set<std::string> preludeReachOf(const ir::Module& m, const std::function<bool(const std::string&)>& inClosure,
                                     const std::set<std::string>* forcedReach = nullptr);

// Erase every prelude declaration of `m` that is not reachable (as `preludeReach` computes it). Returns the
// reached set.
std::set<std::string> pruneUnreachablePrelude(ir::Module& m, const std::set<std::string>* forcedReach = nullptr);

// P42 R8 — one origin's declarations: their slots (indices) in each of the module's declaration lists, ascending.
// A partitioned emit reads a file's declarations from its origin's slots instead of scanning every list per file.
struct OriginSlots {
    std::vector<std::size_t> enums, unions, records, classes, interfaces, globals, extensions, functions;
};
using SlotsByOrigin = std::unordered_map<std::string, OriginSlots>;

// Every origin's slots, in one pass over `m`. Valid while no declaration changes list, slot or origin (a
// ModuleSlice borrows and returns declarations slot for slot, so it keeps them valid).
SlotsByOrigin slotsByOrigin(const ir::Module& m);

// P42 R8 — the closure-wide facts `crossModuleReferences` reads, built ONCE per root instead of once per emitted
// file (S10: rebuilding them per file was a third of a TS build at 400 modules, O(files × declarations)). It reads
// `m` and `slots` again at each query, so `m` must hold every declaration then (no ModuleSlice borrow open).
class ClosureIndex {
public:
    ClosureIndex(const ir::Module& m, const SlotsByOrigin& slots);
    ~ClosureIndex();
    ClosureIndex(const ClosureIndex&) = delete;
    ClosureIndex& operator=(const ClosureIndex&) = delete;

    struct Impl;
    const Impl& impl() const { return *impl_; }

private:
    std::unique_ptr<Impl> impl_;
};

// P40 review r6 #6 — the user declarations of OTHER modules that the code of `fileOrigin` (its declarations in the
// lowered, not yet partitioned, module) spells, keyed by declaring module, each under the name that module emits it
// as. Lowering can reference a name its source never imported (a record or function default filled in at a call
// site in another module), so a target's imports are completed from this set, not only from the source graph.
// P42 D21: `holdsPrelude` — the file also carries its own copy of the prelude it reaches (a per-file-prelude
// target), so what THAT copy spells counts too: a third-party lib's prelude function calling `print` needs the
// `std.io` file imported wherever the copy lands. A std module's declarations count as another module's.
std::map<std::string, std::set<std::string>> crossModuleReferences(const ClosureIndex& index,
                                                                   const std::string& fileOrigin,
                                                                   bool holdsPrelude = false);

} // namespace mintplayer::polyglot
