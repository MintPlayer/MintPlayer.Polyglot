#pragma once

#include "mintplayer/polyglot/ast.hpp"
#include "mintplayer/polyglot/diagnostics.hpp"
#include "mintplayer/polyglot/semantic_model.hpp"

#include <functional>
#include <string>

namespace mintplayer::polyglot {

// Name resolution + type checking for the MVP subset. Annotates every Expr's `type` in place (the
// annotated tree is the typed IR the backends consume). No implicit numeric conversions: an operator's
// operands must share a type. The `print` builtin accepts one i32/f64/bool/string and yields unit.
// Errors are reported into `diags`.
//
// When `model` is non-null, sema records a position-indexed semantic model as a by-product (PRD §4.8):
// definitions and references for the file-local symbols identified by `req`. `compile()` passes nullptr
// and pays nothing; the LSP passes a model to answer go-to-definition / document-symbol queries.
//
// `modules` (P40 review A8) tells sema the D16 module scoping of the merged unit: `visible(fromFile, declFile,
// name)` answers whether a declaration is visible to the module a call site is in (overload resolution only
// considers visible overloads), and `describe(fileId)` names a module for messages. Null = one flat namespace.
struct ModuleVisibility {
    std::function<bool(int fromFile, int declFile, const std::string& name)> visible;
    std::function<std::string(int fileId)> describe;
    // P43 D15: module-level names are declaration keys (declkey.hpp), assigned before sema. `keyOf` is the key of the
    // user module value or union case (and with `types`, the user type) named `name` that module `fromFile` sees — ""
    // for none — so sema can cross-check the name pass. `seenTogether` answers whether some module sees both
    // declarations (in files a and b) of `name`: two same-signature functions conflict only there.
    std::function<std::string(int fromFile, const std::string& name, bool types)> keyOf;
    std::function<bool(int fileA, int fileB, const std::string& name)> seenTogether;
};
void check(CompilationUnit& unit, DiagnosticBag& diags,
           SemanticModel* model = nullptr, const SemanticRequest* req = nullptr,
           const ModuleVisibility* modules = nullptr);

} // namespace mintplayer::polyglot
