#include "mintplayer/polyglot/backend_spec_json.hpp"

#include <algorithm>
#include <set>
#include <string>
#include <vector>

#include "mintplayer/polyglot/ast.hpp"     // isCheckedIntName: spec.checkInt keys are checked integer types
#include "mintplayer/polyglot/backend.hpp" // kPluginSchemaVersion: a missing required key names the schema
#include "mintplayer/polyglot/json.hpp"

namespace mintplayer::polyglot {

namespace {
// constexpr char arrays: zero dynamic init, so loadBackendSpec is safe to call from any TU's static
// initialization (std::string globals here once made a static-init-order abort in the CLI).
constexpr const char* kBlockAllman = "bracesAllman";
constexpr const char* kBlockKnR    = "bracesKnR";
constexpr const char* kBlockColon  = "colonIndent";

void loadStringMap(const json::Value& obj, std::unordered_map<std::string, std::string>& out) {
    for (const auto& kv : obj.members)
        if (kv.second.kind == json::Value::Kind::String) out[kv.first] = kv.second.asString();
}

// P42 D21: the first identifier in `text` that is in the Core's generated space — `_pg_` followed by a name holding a
// double underscore (`_pg_string__charAt`, the free function of a std/library bodied extension or static) — or "".
// Purely lexical (identifier characters are [A-Za-z0-9_] on every target), so it stays language-agnostic.
std::string coreGeneratedNameIn(const std::string& text) {
    auto ident = [](char c) {
        return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '_';
    };
    for (std::size_t i = text.find("_pg_"); i != std::string::npos; i = text.find("_pg_", i + 1)) {
        if (i > 0 && ident(text[i - 1])) continue; // inside a longer identifier (`__pg_t1`, `x_pg_y`)
        std::size_t j = i + 4;
        while (j < text.size() && ident(text[j])) ++j;
        const std::string id = text.substr(i, j - i);
        if (id.find("__", 3) != std::string::npos) return id;
    }
    return {};
}
} // namespace

SpecLoadResult loadBackendSpec(const std::string& json) {
    std::string err;
    json::Value doc = json::parse(json, err);
    if (!err.empty()) {
        SpecLoadResult r;
        r.errors.push_back("backend spec: " + err);
        return r;
    }
    return loadBackendSpec(doc);
}

SpecLoadResult loadBackendSpec(const json::Value& doc) {
    SpecLoadResult r;
    if (doc.kind != json::Value::Kind::Object) {
        r.errors.push_back("backend spec must be a JSON object");
        return r;
    }
    const json::Value& name = doc["name"];
    if (name.kind != json::Value::Kind::String || name.asString().empty()) {
        r.errors.push_back("backend spec: missing or empty 'name'");
        return r;
    }
    r.spec.name = name.asString();

    loadStringMap(doc["scalarType"], r.spec.scalarType);
    loadStringMap(doc["intSuffix"], r.spec.intSuffix);
    loadStringMap(doc["binaryOp"], r.spec.binaryOp);
    loadStringMap(doc["wrapInt"], r.spec.wrapInt);
    loadStringMap(doc["preludes"], r.spec.preludes);
    // P42 D21: a std module's file exports its guards by those generated names and the files using them import them
    // beside their own preludes, so a prelude helper of that shape would silently replace one (Python rebinds the
    // name; PHP's function_exists guard keeps whichever loads first). A plugin's helpers are `_pg_<name>`, no `__`.
    {
        std::vector<std::string> ids;
        for (const auto& kv : r.spec.preludes) ids.push_back(kv.first);
        std::sort(ids.begin(), ids.end()); // deterministic error order
        for (const auto& id : ids)
            if (const std::string hit = coreGeneratedNameIn(r.spec.preludes[id]); !hit.empty())
                r.errors.push_back("backend spec: prelude '" + id + "' spells '" + hit +
                                   "', a name of the shape the compiler generates (`_pg_<Owner>__<member>`); name the "
                                   "helper without a double underscore");
    }
    { // review r5: prelude -> the preludes it needs; every name must be a declared prelude (anti-silent-drop)
        const json::Value& pr = doc["preludeRequires"];
        if (pr.kind == json::Value::Kind::Object) {
            for (const auto& [k, v] : pr.members) {
                if (!r.spec.preludes.count(k))
                    r.errors.push_back("backend spec: preludeRequires names '" + k + "', which is not a declared prelude");
                if (v.kind != json::Value::Kind::Array) {
                    r.errors.push_back("backend spec: preludeRequires['" + k + "'] must be an array of prelude names");
                    continue;
                }
                for (const auto& d : v.items()) {
                    if (d.kind != json::Value::Kind::String || !r.spec.preludes.count(d.asString()))
                        r.errors.push_back("backend spec: preludeRequires['" + k + "'] names '" + d.asString() +
                                           "', which is not a declared prelude");
                    else r.spec.preludeRequires[k].push_back(d.asString());
                }
            }
        } else if (pr.kind != json::Value::Kind::Null) {
            r.errors.push_back("backend spec: preludeRequires must be an object of prelude -> [prelude, ...]");
        }
    }
    { // P42 R7: checked type -> {"template": "...$x...", "requires": [prelude, ...]}
        const json::Value& ck = doc["checkInt"];
        if (ck.kind == json::Value::Kind::Object) {
            for (const auto& [k, v] : ck.members) {
                if (!isCheckedIntName(k)) {
                    r.errors.push_back("backend spec: checkInt names '" + k + "', which is not a checked integer type");
                    continue;
                }
                if (r.spec.wrapInt.count(k))
                    r.errors.push_back("backend spec: '" + k + "' has both a wrapInt row and a checkInt entry; a checked "
                                       "type is checked, never wrapped");
                const bool isObject = v.kind == json::Value::Kind::Object;
                if (!isObject || v["template"].kind != json::Value::Kind::String ||
                    v["template"].asString().find("$x") == std::string::npos) {
                    r.errors.push_back("backend spec: checkInt['" + k + "'] must be an object whose 'template' is a "
                                       "string holding '$x'");
                    continue;
                }
                BackendSpec::CheckInt entry;
                entry.tmpl = v["template"].asString();
                const json::Value& req = v["requires"];
                if (req.kind == json::Value::Kind::Array) {
                    for (const auto& d : req.items()) {
                        if (d.kind != json::Value::Kind::String)
                            r.errors.push_back("backend spec: checkInt['" + k + "'].requires must hold prelude names (strings)");
                        else if (!r.spec.preludes.count(d.asString()))
                            r.errors.push_back("backend spec: checkInt['" + k + "'].requires names '" + d.asString() +
                                               "', which is not a declared prelude");
                        else entry.preludeKeys.push_back(d.asString());
                    }
                } else if (req.kind != json::Value::Kind::Null) {
                    r.errors.push_back("backend spec: checkInt['" + k + "'].requires must be an array of prelude names");
                }
                r.spec.checkInt[k] = std::move(entry);
            }
        } else if (ck.kind != json::Value::Kind::Null) {
            r.errors.push_back("backend spec: checkInt must be an object of checked type -> {template, requires}");
        }
    }

    for (const auto& kv : doc["delimited"].members) {
        const json::Value& d = kv.second;
        r.spec.delimited[kv.first] = {d["open"].asString(), d["sep"].asString(), d["close"].asString()};
    }

    const std::string bs = doc["blockStyle"].asString();
    if (bs.empty() || bs == kBlockKnR) r.spec.blockStyle = BlockStyle::BracesKnR;
    else if (bs == kBlockAllman)       r.spec.blockStyle = BlockStyle::BracesAllman;
    else if (bs == kBlockColon)        r.spec.blockStyle = BlockStyle::ColonIndent;
    else {
        r.errors.push_back("backend spec: unknown blockStyle '" + bs + "'");
        return r;
    }

    auto strOr = [&](const char* key, const std::string& dflt) {
        const json::Value& v = doc[key];
        return v.kind == json::Value::Kind::String ? v.asString() : dflt;
    };
    r.spec.stmtEnd      = strOr("stmtEnd", ";");
    r.spec.throwKeyword = strOr("throwKeyword", "throw");
    r.spec.rethrow      = strOr("rethrow", "throw;");
    r.spec.memberOp     = strOr("memberOp", ".");
    r.spec.trueLit      = strOr("trueLit", "true");
    r.spec.falseLit     = strOr("falseLit", "false");
    r.spec.nullLit      = strOr("nullLit", "null");
    r.spec.enumMemberOp   = strOr("enumMemberOp", ".");
    r.spec.constArrayOpen  = strOr("constArrayOpen", "[");
    r.spec.constArrayClose = strOr("constArrayClose", "]");
    r.spec.linksWithoutImports   = doc["linksWithoutImports"].asBool(false);
    {
        // P43 D4: `localScoping` replaces the boolean `forbidsShadowedLocals` (which meant "noShadow"); a manifest that
        // still carries the old key hears its replacement rather than having it ignored.
        if (doc["forbidsShadowedLocals"].kind != json::Value::Kind::Null)
            r.errors.push_back("backend spec: 'forbidsShadowedLocals' was replaced by 'localScoping' — write "
                               "\"localScoping\": \"noShadow\" for a target that forbids a nested local reusing an "
                               "enclosing name (C# CS0136)");
        const json::Value& ls = doc["localScoping"];
        const std::string s = ls.kind == json::Value::Kind::String ? ls.asString() : std::string();
        if (ls.kind == json::Value::Kind::Null || s == "lexical") r.spec.localScoping = LocalScoping::Lexical;
        else if (s == "noShadow") r.spec.localScoping = LocalScoping::NoShadow;
        else if (s == "function") r.spec.localScoping = LocalScoping::Function;
        else
            r.errors.push_back("backend spec: 'localScoping' must be \"lexical\", \"noShadow\" or \"function\"");
    }
    {
        const json::Value& ng = doc["namespaceGranularity"]; // P43 D15
        const std::string s = ng.kind == json::Value::Kind::String ? ng.asString() : std::string();
        if (ng.kind == json::Value::Kind::Null || s == "closure") r.spec.namespaceGranularity = NamespaceGranularity::Closure;
        else if (s == "directory") r.spec.namespaceGranularity = NamespaceGranularity::Directory;
        else if (s == "file") r.spec.namespaceGranularity = NamespaceGranularity::File;
        else
            r.errors.push_back("backend spec: 'namespaceGranularity' must be \"file\", \"directory\" or \"closure\"");
    }
    if (const json::Value& ml = doc["moduleLayout"]; ml.kind != json::Value::Kind::Null) { // P43 D18
        if (ml.kind != json::Value::Kind::Object) {
            r.errors.push_back("backend spec: 'moduleLayout' must be an object");
        } else {
            ModuleLayout& l = r.spec.moduleLayout;
            l.present = true;
            l.classSuffix = ml["classSuffix"].asString();
            l.separator = ml["separator"].asString();
            l.qualifiedPrefix = ml["qualifiedPrefix"].asString();
            l.rootOption = ml["rootOption"].asString();
            l.caseInsensitive = ml["caseInsensitive"].asBool(false);
            l.preludeClass = ml["preludeClass"].asString();
            l.namespacesHideTypes = ml["namespacesHideTypes"].asBool(false);
            if (const json::Value& ic = ml["identifierCharacters"]; ic.kind != json::Value::Kind::Null) {
                l.identifierCharacters = ic.kind == json::Value::Kind::String ? ic.asString() : std::string();
                if (!isIdentifierRule(l.identifierCharacters))
                    r.errors.push_back("backend spec: 'moduleLayout.identifierCharacters' must be one of " +
                                       std::string(kIdentifierRules));
            }
            static const std::set<std::string> kinds{"record", "class", "interface", "enum", "union", "unionCase"};
            if (const json::Value& nm = ml["namespaceMembers"]; nm.kind == json::Value::Kind::Array) {
                for (const auto& k : nm.items())
                    if (k.kind == json::Value::Kind::String && kinds.count(k.asString()))
                        l.namespaceMembers.push_back(k.asString());
                    else
                        r.errors.push_back("backend spec: 'moduleLayout.namespaceMembers' entries must be one of "
                                           "record, class, interface, enum, union, unionCase");
            } else if (nm.kind != json::Value::Kind::Null) {
                r.errors.push_back("backend spec: 'moduleLayout.namespaceMembers' must be an array");
            }
            if (l.classSuffix.empty() || l.separator.empty())
                r.errors.push_back("backend spec: 'moduleLayout' needs a non-empty 'classSuffix' and 'separator'");
            if (r.spec.namespaceGranularity != NamespaceGranularity::Directory)
                r.errors.push_back("backend spec: 'moduleLayout' needs \"namespaceGranularity\": \"directory\"");
        }
    } else if (r.spec.namespaceGranularity == NamespaceGranularity::Directory) {
        r.errors.push_back("backend spec: \"namespaceGranularity\": \"directory\" needs a 'moduleLayout'");
    }
    if (const json::Value& ri = doc["relativeImports"]; ri.kind != json::Value::Kind::Null) { // P43 D13
        if (ri.kind != json::Value::Kind::Object) {
            r.errors.push_back("backend spec: 'relativeImports' must be an object");
        } else {
            RelativeImports& x = r.spec.relativeImports;
            x.style = ri["style"].asString();
            if (x.style != "esm" && x.style != "slash" && x.style != "dotted")
                r.errors.push_back("backend spec: 'relativeImports.style' must be \"esm\", \"slash\" or \"dotted\"");
            if (const json::Value& ic = ri["identifierCharacters"]; ic.kind != json::Value::Kind::Null) {
                x.identifierCharacters = ic.kind == json::Value::Kind::String ? ic.asString() : std::string();
                if (!isIdentifierRule(x.identifierCharacters))
                    r.errors.push_back("backend spec: 'relativeImports.identifierCharacters' must be one of " +
                                       std::string(kIdentifierRules));
            }
            if (const json::Value& rs = ri["reserved"]; rs.kind == json::Value::Kind::Array) {
                for (const auto& w : rs.items())
                    if (w.kind == json::Value::Kind::String) x.reserved.push_back(w.asString());
                    else r.errors.push_back("backend spec: 'relativeImports.reserved' entries must be strings");
            } else if (rs.kind != json::Value::Kind::Null) {
                r.errors.push_back("backend spec: 'relativeImports.reserved' must be an array");
            }
            if (const json::Value& li = ri["libraries"]; li.kind == json::Value::Kind::Bool) x.libraries = li.boolean; // P47
            else if (li.kind != json::Value::Kind::Null)
                r.errors.push_back("backend spec: 'relativeImports.libraries' must be true or false");
        }
    }
    if (const json::Value& sp = doc["stdPackage"]; sp.kind != json::Value::Kind::Null) { // P47 D19
        r.spec.stdPackage = sp.kind == json::Value::Kind::String ? sp.asString() : std::string();
        if (r.spec.stdPackage.empty()) r.errors.push_back("backend spec: 'stdPackage' must be a non-empty string");
    }
    if (const json::Value& pm = doc["packageMarker"]; pm.kind != json::Value::Kind::Null) { // P43 D13
        r.spec.packageMarker = pm.kind == json::Value::Kind::String ? pm.asString() : std::string();
        if (r.spec.packageMarker.empty() || r.spec.packageMarker.find_first_of("/\\.") != std::string::npos)
            r.errors.push_back("backend spec: 'packageMarker' must be a non-empty file stem (no folder, no extension)");
    }
    r.spec.expressionOnlyLambdas = doc["expressionOnlyLambdas"].asBool(false);
    r.spec.nativeCompoundAssign  = doc["nativeCompoundAssign"].asBool(false);
    r.spec.operandSnapshot       = doc["operandSnapshot"].asString();
    if (!r.spec.operandSnapshot.empty() && (r.spec.operandSnapshot.find("{tmp}") == std::string::npos ||
                                            r.spec.operandSnapshot.find("{0}") == std::string::npos)) {
        r.errors.push_back("backend spec: 'operandSnapshot' must spell both '{tmp}' (the temp) and '{0}' (the operand)");
        return r;
    }
    r.spec.widenComparedRead = doc["widenComparedRead"].asString(); // P44 D8 (issue #104)
    if (!r.spec.widenComparedRead.empty() && (r.spec.widenComparedRead.find("{0}") == std::string::npos ||
                                              r.spec.widenComparedRead.find("{type}") == std::string::npos)) {
        r.errors.push_back("backend spec: 'widenComparedRead' must spell both '{0}' (the read) and '{type}' (its declared type)");
        return r;
    }
    r.spec.modulePrivate = doc["modulePrivate"].asString(); // P44 D14 (#103); required at plugin load (backend.cpp)
    if (!r.spec.modulePrivate.empty() && r.spec.modulePrivate != "fact" && r.spec.modulePrivate != "underscore" &&
        r.spec.modulePrivate != "public") {
        r.errors.push_back("backend spec: 'modulePrivate' must be \"fact\", \"underscore\" or \"public\" (got \"" +
                           r.spec.modulePrivate + "\")");
        return r;
    }
    r.spec.indexCheck = doc["indexCheck"].asString(); // P45 D15 (#113); required at plugin load (backend.cpp)
    if (!r.spec.indexCheck.empty() && r.spec.indexCheck != "native" && r.spec.indexCheck != "rule") {
        r.errors.push_back("backend spec: 'indexCheck' must be \"native\" or \"rule\" (got \"" + r.spec.indexCheck + "\")");
        return r;
    }
    r.spec.nativeCoalesceAssign  = doc["nativeCoalesceAssign"].asBool(false);
    { // P40 review r5 item 23: required — a forgotten order would silently write a rebound slot (anti-silent-drop)
        const json::Value& ao = doc["assignmentOrder"];
        const std::string s = ao.kind == json::Value::Kind::String ? ao.asString() : std::string();
        // P40 review r8: a manifest built before the key existed (it has no `assignmentOrder` at all) hears which key
        // is missing and which manifest schema requires it — a third-party author's first sight of the change.
        if (s == "targetFirst") r.spec.assignValueFirst = false;
        else if (s == "valueFirst") r.spec.assignValueFirst = true;
        else if (ao.kind == json::Value::Kind::Null)
            r.errors.push_back("backend spec: missing required key 'assignmentOrder', which manifest schema " +
                               std::to_string(kPluginSchemaVersion) + " requires: \"targetFirst\" (a plain assignment "
                               "evaluates the target's receiver/indices before the value) or \"valueFirst\" (the value "
                               "first); the plugin was built for an earlier engine — add the key and rebuild it");
        else r.errors.push_back("backend spec: 'assignmentOrder' must be \"targetFirst\" (a plain assignment evaluates "
                                "the target's receiver/indices before the value) or \"valueFirst\" (the value first)");
    }
    { // P40 review r4 items 18/21
        const json::Value& es = doc["exprStmt"];
        if (es.kind == json::Value::Kind::Object) {
            for (const auto& m : es.members)
                if (m.first != "discardPrefix" && m.first != "parenIfStarts")
                    r.errors.push_back("exprStmt: unknown key '" + m.first + "' (discardPrefix, parenIfStarts)");
            r.spec.exprStmtDiscardPrefix = es["discardPrefix"].asString();
            for (const json::Value& k : es["parenIfStarts"].items()) {
                if (k.asString().empty()) r.errors.push_back("exprStmt.parenIfStarts: an empty token");
                else r.spec.exprStmtParenIfStarts.push_back(k.asString());
            }
        } else if (es.kind != json::Value::Kind::Null) r.errors.push_back("exprStmt must be an object");
    }
    // P40 review r7: declaration kinds with no runtime binding on this target (validated: a typo would re-break imports)
    auto importKinds = [&](const char* key, std::initializer_list<const char*> allowed, std::vector<std::string>& out) {
        const json::Value& ti = doc[key];
        if (ti.kind == json::Value::Kind::Array) {
            for (const json::Value& k : ti.items()) {
                const std::string s = k.asString();
                bool ok = false;
                std::string list;
                for (const char* a : allowed) { ok = ok || s == a; list += (list.empty() ? "" : ", ") + std::string(a); }
                if (!ok) r.errors.push_back(std::string(key) + ": unknown declaration kind '" + s + "' (" + list + ")");
                else out.push_back(s);
            }
        } else if (ti.kind != json::Value::Kind::Null) r.errors.push_back(std::string(key) + " must be an array");
    };
    const std::size_t errorsBefore = r.errors.size();
    importKinds("typeOnlyImports", {"union", "interface"}, r.spec.typeOnlyImports);
    importKinds("unboundImports", {"union", "unionCase", "interface"}, r.spec.unboundImports);
    if (r.errors.size() != errorsBefore) return r; // a load error (r.ok stays false)

    // P40 A1: per-context literal spelling. Shape-checked here so a broken context never emits a literal the
    // target misreads: every context names its quote, maps the backslash and that quote, and carries a
    // code-point template able to spell any BMP character (the `\x$H2` form cannot carry U+2028).
    if (doc.has("escapes")) {
        r.errors.push_back("backend spec: 'escapes' was replaced by 'literals' (P40, manifest schema 2)");
        return r;
    }
    const json::Value& lits = doc["literals"];
    if (lits.kind != json::Value::Kind::Null && lits.kind != json::Value::Kind::Object) {
        r.errors.push_back("backend spec: 'literals' must be an object of named contexts");
        return r;
    }
    for (const auto& kv : lits.members) {
        const std::string where = "backend spec: literals." + kv.first;
        const json::Value& c = kv.second;
        if (c.kind != json::Value::Kind::Object) { r.errors.push_back(where + " must be an object"); return r; }
        for (const auto& m : c.members)
            if (m.first != "quote" && m.first != "map" && m.first != "codepoint" && m.first != "astral") {
                r.errors.push_back(where + ": unknown key '" + m.first + "' (quote, map, codepoint, astral)");
                return r;
            }
        BackendSpec::LiteralContext lc;
        lc.quote = c["quote"].asString();
        loadStringMap(c["map"], lc.map);
        lc.codepoint = c["codepoint"].asString();
        lc.astral = c["astral"].asString();
        if (lc.quote.empty()) { r.errors.push_back(where + " needs a 'quote'"); return r; }
        if (!lc.map.count("\\") || !lc.map.count(lc.quote)) {
            r.errors.push_back(where + ": 'map' must escape the backslash and the context's quote (" + lc.quote + ")");
            return r;
        }
        auto holes = [](const std::string& t) {
            int n = 0;
            for (std::size_t p = 0; (p = t.find("$H", p)) != std::string::npos; p += 2) ++n;
            return n;
        };
        const bool bmpOk = holes(lc.codepoint) == 1 && lc.codepoint.find("$H2") == std::string::npos;
        if (!bmpOk) {
            r.errors.push_back(where + " needs a 'codepoint' template with one $H4, $H8 or $H hole (one that can "
                                       "spell any BMP character)");
            return r;
        }
        if (!lc.astral.empty() && lc.astral != "surrogates" &&
            (holes(lc.astral) != 1 || lc.astral.find("$H4") != std::string::npos ||
             lc.astral.find("$H2") != std::string::npos)) {
            r.errors.push_back(where + ": 'astral' is \"surrogates\" or a template with one $H8 or $H hole");
            return r;
        }
        r.spec.literals[kv.first] = std::move(lc);
    }
    for (const auto& kv : doc["tables"].members)
        if (kv.second.kind == json::Value::Kind::Object) loadStringMap(kv.second, r.spec.tables[kv.first]);

    const json::Value& gen = doc["generics"];
    if (gen.kind == json::Value::Kind::Object) {
        r.spec.genericsStyle       = gen["style"].asString();
        r.spec.genericsBoundsIntro = gen["boundsIntro"].asString();
        r.spec.genericsBoundsSep   = gen["boundsSep"].asString();
        r.spec.genericsClassMarker = gen["classMarker"].asString(); // P43 D9
        for (const json::Value& k : gen["erase"].items())
            if (k.kind == json::Value::Kind::String) r.spec.genericsErase.insert(k.asString());
    }

    const json::Value& an = doc["absentNormalize"]; // P40 review A1
    if (an.kind == json::Value::Kind::Object) {
        r.spec.absentNormalizePrefix = an["prefix"].asString();
        r.spec.absentNormalizeSuffix = an["suffix"].asString();
        if (r.spec.absentNormalizeSuffix.empty())
            r.errors.push_back("absentNormalize needs a non-empty 'suffix'");
        for (const json::Value& k : an["foldedBy"].items()) { // P40 review r4 item 16
            const std::string s = k.asString();
            if (s != "coalesce" && s != "nullAssert" && s != "nullSafe")
                r.errors.push_back("absentNormalize.foldedBy: unknown consumer '" + s +
                                   "' (known: coalesce, nullAssert, nullSafe)");
            else r.spec.absentFoldedBy.push_back(s);
        }
        if (r.spec.absentFoldedBy.empty())
            r.errors.push_back("absentNormalize needs a non-empty 'foldedBy' (the consumers that fold every absent "
                               "form on this target: coalesce, nullAssert, nullSafe)");
    }

    const json::Value& wa = doc["wrapAtom"];
    if (wa.kind == json::Value::Kind::Object) {
        if (wa["recv"].kind != json::Value::Kind::Null) // P40 review A6: the opt-in wrap list became a primary list
            r.errors.push_back("wrapAtom.recv was replaced by wrapAtom.recvPrimary (the kinds emitted as primary "
                               "expressions; every other receiver is parenthesized)");
        for (const json::Value& k : wa["recvPrimary"].items())
            if (k.kind == json::Value::Kind::String) r.spec.wrapAtomRecvPrimary.push_back(k.asString());
        if (wa["unary"].kind != json::Value::Kind::Null) // P40 review A6: derived from recvPrimary now
            r.errors.push_back("wrapAtom.unary was removed (a unary operand follows wrapAtom.recvPrimary)");
    }

    const json::Value& ids = doc["identifiers"];
    if (ids.kind == json::Value::Kind::Object) {
        for (const json::Value& k : ids["keywords"].items())
            if (k.kind == json::Value::Kind::String) r.spec.keywords.insert(k.asString());
        // P40 review r4 item 22: the runtime names the generated code refers to UNQUALIFIED in the scope a user
        // name lives in (Python builtins such as `max`/`len`, JS globals such as `TypeError`/`Math`, PHP builtin
        // classes in the global namespace). A user identifier spelling one is escaped exactly like a keyword, so
        // it can neither shadow what the emitted code calls nor redeclare a builtin class.
        for (const json::Value& k : ids["runtimeNames"].items())
            if (k.kind == json::Value::Kind::String) r.spec.keywords.insert(k.asString());
        // P40 review r5: builtin class names, escaped only where a type name is spelled (specIdentType).
        for (const json::Value& k : ids["classBuiltins"].items())
            if (k.kind == json::Value::Kind::String) r.spec.classBuiltins.insert(k.asString());
        if (ids["caseInsensitive"].kind == json::Value::Kind::Bool)
            r.spec.identifiersCaseInsensitive = ids["caseInsensitive"].asBool();
        // P40 review r5 #24: a user identifier the generated code would misread, respelled whole (C#: a user `_`
        // is the discard `_ = …` the emitter writes for a dropped value; `@_` is still `_`, so it cannot escape).
        const json::Value& rn = ids["renames"];
        if (rn.kind == json::Value::Kind::Object) {
            for (const auto& [k, v] : rn.members) {
                if (v.kind != json::Value::Kind::String || v.asString().empty())
                    r.errors.push_back("backend spec: identifiers.renames['" + k + "'] must be a non-empty string");
                else r.spec.renames[k] = v.asString();
            }
        } else if (rn.kind != json::Value::Kind::Null) {
            r.errors.push_back("backend spec: identifiers.renames must be an object of name -> spelling");
        }
        // P40 review r6: class/record names refused on this target, each with its reason.
        const json::Value& rc = ids["classNames"];
        if (rc.kind == json::Value::Kind::Object) {
            for (const auto& [k, v] : rc.members) {
                if (v.kind != json::Value::Kind::String || v.asString().empty())
                    r.errors.push_back("backend spec: identifiers.classNames['" + k + "'] must be a non-empty reason");
                else r.spec.refusedClassNames[k] = v.asString();
            }
        } else if (rc.kind != json::Value::Kind::Null) {
            r.errors.push_back("backend spec: identifiers.classNames must be an object of name -> reason");
        }
        const json::Value& esc = ids["escape"];
        if (esc.kind == json::Value::Kind::Object) {
            r.spec.escapeStrategy = esc["strategy"].asString();
            r.spec.escapeWith     = esc["with"].asString();
        }
        const json::Value& man = ids["mangle"];
        if (man.kind == json::Value::Kind::Object) {
            r.spec.mangleFrom = man["replace"].asString();
            r.spec.mangleTo   = man["with"].asString();
        }
        for (const json::Value& k : ids["reserved"].items())
            if (k.kind == json::Value::Kind::String) r.spec.reservedNames.push_back(k.asString());
        for (const json::Value& k : ids["globals"].items())
            if (k.kind == json::Value::Kind::String) r.spec.globalNames.push_back(k.asString());
        const json::Value& fb = ids["functionBuiltins"];
        if (fb.kind == json::Value::Kind::Object) {
            r.spec.fnBuiltinSuffix = fb["suffix"].asString();
            for (const json::Value& k : fb["names"].items())
                if (k.kind == json::Value::Kind::String) r.spec.fnBuiltins.insert(k.asString());
        }
    }

    // Anti-silent-drop: every check above that pushes an error without returning (an unknown exprStmt key, a
    // bad assignmentOrder, …) still fails the load — a spec is either fully valid or not loaded.
    r.ok = r.errors.empty();
    return r;
}

std::string backendSpecToJson(const BackendSpec& spec) {
    auto mapJson = [](const std::unordered_map<std::string, std::string>& m) {
        std::string o = "{";
        bool first = true;
        for (const auto& kv : m) {
            if (!first) o += ",";
            first = false;
            o += json::quote(kv.first) + ":" + json::quote(kv.second);
        }
        return o + "}";
    };

    std::string delim = "{";
    bool first = true;
    for (const auto& kv : spec.delimited) {
        if (!first) delim += ",";
        first = false;
        delim += json::quote(kv.first) + ":{\"open\":" + json::quote(kv.second.open) +
                 ",\"sep\":" + json::quote(kv.second.sep) + ",\"close\":" + json::quote(kv.second.close) + "}";
    }
    delim += "}";

    const std::string bs = spec.blockStyle == BlockStyle::BracesAllman ? kBlockAllman
                         : spec.blockStyle == BlockStyle::ColonIndent  ? kBlockColon
                                                                       : kBlockKnR;

    std::string gen;
    if (!spec.genericsStyle.empty()) {
        std::vector<std::string> er(spec.genericsErase.begin(), spec.genericsErase.end());
        std::sort(er.begin(), er.end()); // deterministic serialization
        gen = ",\"generics\":{\"style\":" + json::quote(spec.genericsStyle) +
              ",\"boundsIntro\":" + json::quote(spec.genericsBoundsIntro) +
              ",\"boundsSep\":" + json::quote(spec.genericsBoundsSep) +
              (spec.genericsClassMarker.empty() ? std::string()
                                                : ",\"classMarker\":" + json::quote(spec.genericsClassMarker)) +
              ",\"erase\":[";
        for (std::size_t i = 0; i < er.size(); ++i) { if (i) gen += ","; gen += json::quote(er[i]); }
        gen += "]}";
    }

    std::string wa;
    if (!spec.wrapAtomRecvPrimary.empty()) {
        auto arr = [](const std::vector<std::string>& v) {
            std::string o = "[";
            for (std::size_t i = 0; i < v.size(); ++i) { if (i) o += ","; o += json::quote(v[i]); }
            return o + "]";
        };
        wa = ",\"wrapAtom\":{\"recvPrimary\":" + arr(spec.wrapAtomRecvPrimary) + "}";
    }

    std::string an;
    if (!spec.absentNormalizeSuffix.empty())
        an = ",\"absentNormalize\":{\"prefix\":" + json::quote(spec.absentNormalizePrefix) +
             ",\"suffix\":" + json::quote(spec.absentNormalizeSuffix) + ",\"foldedBy\":[" +
             [&] {
                 std::string o;
                 for (std::size_t i = 0; i < spec.absentFoldedBy.size(); ++i) { if (i) o += ","; o += json::quote(spec.absentFoldedBy[i]); }
                 return o;
             }() + "]}";

    std::string tbls;
    if (!spec.tables.empty()) {
        tbls = ",\"tables\":{";
        bool firstMap = true;
        for (const auto& kv : spec.tables) {
            if (!firstMap) tbls += ",";
            firstMap = false;
            tbls += json::quote(kv.first) + ":" + mapJson(kv.second);
        }
        tbls += "}";
    }

    std::string escs;
    if (!spec.literals.empty()) {
        std::vector<std::string> names;
        for (const auto& kv : spec.literals) names.push_back(kv.first);
        std::sort(names.begin(), names.end()); // deterministic serialization
        escs = ",\"literals\":{";
        for (std::size_t i = 0; i < names.size(); ++i) {
            const auto& c = spec.literals.at(names[i]);
            if (i) escs += ",";
            escs += json::quote(names[i]) + ":{\"quote\":" + json::quote(c.quote) + ",\"map\":" + mapJson(c.map) +
                    ",\"codepoint\":" + json::quote(c.codepoint);
            if (!c.astral.empty()) escs += ",\"astral\":" + json::quote(c.astral);
            escs += "}";
        }
        escs += "}";
    }

    std::string ids;
    if (!spec.keywords.empty() || !spec.escapeStrategy.empty() || !spec.mangleFrom.empty() ||
        !spec.reservedNames.empty() || !spec.globalNames.empty() || !spec.fnBuiltins.empty()) {
        std::vector<std::string> kws(spec.keywords.begin(), spec.keywords.end());
        std::sort(kws.begin(), kws.end()); // deterministic serialization
        ids = ",\"identifiers\":{\"keywords\":[";
        for (std::size_t i = 0; i < kws.size(); ++i) { if (i) ids += ","; ids += json::quote(kws[i]); }
        ids += "]";
        if (!spec.escapeStrategy.empty())
            ids += ",\"escape\":{\"strategy\":" + json::quote(spec.escapeStrategy) +
                   ",\"with\":" + json::quote(spec.escapeWith) + "}";
        if (!spec.mangleFrom.empty())
            ids += ",\"mangle\":{\"replace\":" + json::quote(spec.mangleFrom) +
                   ",\"with\":" + json::quote(spec.mangleTo) + "}";
        auto arr = [](const std::vector<std::string>& v) {
            std::string o = "[";
            for (std::size_t i = 0; i < v.size(); ++i) { if (i) o += ","; o += json::quote(v[i]); }
            return o + "]";
        };
        if (!spec.reservedNames.empty()) ids += ",\"reserved\":" + arr(spec.reservedNames);
        if (!spec.globalNames.empty()) ids += ",\"globals\":" + arr(spec.globalNames);
        if (spec.identifiersCaseInsensitive) ids += ",\"caseInsensitive\":true";
        if (!spec.classBuiltins.empty()) { // review r5
            std::vector<std::string> cb(spec.classBuiltins.begin(), spec.classBuiltins.end());
            std::sort(cb.begin(), cb.end());
            ids += ",\"classBuiltins\":" + arr(cb);
        }
        if (!spec.renames.empty()) { // review r5 #24
            std::vector<std::string> ks;
            for (const auto& [k, v] : spec.renames) ks.push_back(k);
            std::sort(ks.begin(), ks.end()); // deterministic serialization
            ids += ",\"renames\":{";
            for (std::size_t i = 0; i < ks.size(); ++i)
                ids += (i ? "," : "") + json::quote(ks[i]) + ":" + json::quote(spec.renames.at(ks[i]));
            ids += "}";
        }
        if (!spec.refusedClassNames.empty()) { // review r6
            std::vector<std::string> ks;
            for (const auto& [k, v] : spec.refusedClassNames) ks.push_back(k);
            std::sort(ks.begin(), ks.end());
            ids += ",\"classNames\":{";
            for (std::size_t i = 0; i < ks.size(); ++i)
                ids += (i ? "," : "") + json::quote(ks[i]) + ":" + json::quote(spec.refusedClassNames.at(ks[i]));
            ids += "}";
        }
        if (!spec.fnBuiltins.empty()) {
            std::vector<std::string> fbs(spec.fnBuiltins.begin(), spec.fnBuiltins.end());
            std::sort(fbs.begin(), fbs.end()); // deterministic serialization
            ids += ",\"functionBuiltins\":{\"suffix\":" + json::quote(spec.fnBuiltinSuffix) +
                   ",\"names\":" + arr(fbs) + "}";
        }
        ids += "}";
    }

    return "{\"name\":" + json::quote(spec.name) +
           ",\"scalarType\":" + mapJson(spec.scalarType) +
           ",\"intSuffix\":" + mapJson(spec.intSuffix) +
           ",\"binaryOp\":" + mapJson(spec.binaryOp) +
           ",\"wrapInt\":" + mapJson(spec.wrapInt) +
           [&] { // P42 R7: deterministic serialization of checkInt (omitted when empty)
               if (spec.checkInt.empty()) return std::string();
               std::vector<std::string> ks;
               for (const auto& [k, v] : spec.checkInt) ks.push_back(k);
               std::sort(ks.begin(), ks.end());
               std::string o = ",\"checkInt\":{";
               for (std::size_t i = 0; i < ks.size(); ++i) {
                   const auto& c = spec.checkInt.at(ks[i]);
                   o += (i ? "," : "") + json::quote(ks[i]) + ":{\"template\":" + json::quote(c.tmpl) + ",\"requires\":[";
                   for (std::size_t j = 0; j < c.preludeKeys.size(); ++j)
                       o += (j ? "," : "") + json::quote(c.preludeKeys[j]);
                   o += "]}";
               }
               return o + "}";
           }() +
           ",\"preludes\":" + mapJson(spec.preludes) +
           [&] { // review r5: deterministic serialization of preludeRequires (omitted when empty)
               if (spec.preludeRequires.empty()) return std::string();
               std::vector<std::string> ks;
               for (const auto& [k, v] : spec.preludeRequires) ks.push_back(k);
               std::sort(ks.begin(), ks.end());
               std::string o = ",\"preludeRequires\":{";
               for (std::size_t i = 0; i < ks.size(); ++i) {
                   o += (i ? "," : "") + json::quote(ks[i]) + ":[";
                   const auto& v = spec.preludeRequires.at(ks[i]);
                   for (std::size_t j = 0; j < v.size(); ++j) o += (j ? "," : "") + json::quote(v[j]);
                   o += "]";
               }
               return o + "}";
           }() +
           ",\"delimited\":" + delim +
           ",\"blockStyle\":" + json::quote(bs) +
           ",\"stmtEnd\":" + json::quote(spec.stmtEnd) +
           ",\"throwKeyword\":" + json::quote(spec.throwKeyword) +
           ",\"rethrow\":" + json::quote(spec.rethrow) +
           ",\"memberOp\":" + json::quote(spec.memberOp) +
           ",\"trueLit\":" + json::quote(spec.trueLit) +
           ",\"falseLit\":" + json::quote(spec.falseLit) +
           ",\"nullLit\":" + json::quote(spec.nullLit) +
           ",\"enumMemberOp\":" + json::quote(spec.enumMemberOp) +
           ",\"constArrayOpen\":" + json::quote(spec.constArrayOpen) +
           ",\"constArrayClose\":" + json::quote(spec.constArrayClose) +
           std::string(",\"linksWithoutImports\":") + (spec.linksWithoutImports ? "true" : "false") +
           std::string(",\"localScoping\":") +
               (spec.localScoping == LocalScoping::NoShadow   ? "\"noShadow\""
                : spec.localScoping == LocalScoping::Function ? "\"function\""
                                                              : "\"lexical\"") +
           std::string(",\"namespaceGranularity\":") +
               (spec.namespaceGranularity == NamespaceGranularity::File        ? "\"file\""
                : spec.namespaceGranularity == NamespaceGranularity::Directory ? "\"directory\""
                                                                               : "\"closure\"") +
           (!spec.moduleLayout.present
                ? std::string()
                : ",\"moduleLayout\":{\"classSuffix\":" + json::quote(spec.moduleLayout.classSuffix) +
                      ",\"separator\":" + json::quote(spec.moduleLayout.separator) +
                      ",\"qualifiedPrefix\":" + json::quote(spec.moduleLayout.qualifiedPrefix) +
                      ",\"rootOption\":" + json::quote(spec.moduleLayout.rootOption) +
                      ",\"caseInsensitive\":" + (spec.moduleLayout.caseInsensitive ? "true" : "false") +
                      ",\"preludeClass\":" + json::quote(spec.moduleLayout.preludeClass) +
                      ",\"namespacesHideTypes\":" + (spec.moduleLayout.namespacesHideTypes ? "true" : "false") +
                      ",\"identifierCharacters\":" + json::quote(spec.moduleLayout.identifierCharacters) +
                      ",\"namespaceMembers\":[" +
                      [&] {
                          std::string s;
                          for (const auto& k : spec.moduleLayout.namespaceMembers)
                              s += (s.empty() ? "" : ",") + json::quote(k);
                          return s;
                      }() +
                      "]}") +
           ",\"relativeImports\":{\"style\":" + json::quote(spec.relativeImports.style) +
           ",\"identifierCharacters\":" + json::quote(spec.relativeImports.identifierCharacters) + ",\"reserved\":[" +
           [&] {
               std::string s;
               for (const auto& w : spec.relativeImports.reserved) s += (s.empty() ? "" : ",") + json::quote(w);
               return s;
           }() +
           "],\"libraries\":" + (spec.relativeImports.libraries ? "true" : "false") + "}" +
           (spec.packageMarker.empty() ? std::string() : ",\"packageMarker\":" + json::quote(spec.packageMarker)) +
           (spec.stdPackage.empty() ? std::string() : ",\"stdPackage\":" + json::quote(spec.stdPackage)) +
           std::string(",\"expressionOnlyLambdas\":") + (spec.expressionOnlyLambdas ? "true" : "false") +
           std::string(",\"nativeCompoundAssign\":") + (spec.nativeCompoundAssign ? "true" : "false") +
           (spec.operandSnapshot.empty() ? std::string() : ",\"operandSnapshot\":" + json::quote(spec.operandSnapshot)) +
           (spec.widenComparedRead.empty() ? std::string() : ",\"widenComparedRead\":" + json::quote(spec.widenComparedRead)) +
           (spec.modulePrivate.empty() ? std::string() : ",\"modulePrivate\":" + json::quote(spec.modulePrivate)) +
           (spec.indexCheck.empty() ? std::string() : ",\"indexCheck\":" + json::quote(spec.indexCheck)) +
           std::string(",\"nativeCoalesceAssign\":") + (spec.nativeCoalesceAssign ? "true" : "false") +
           std::string(",\"assignmentOrder\":") + (spec.assignValueFirst ? "\"valueFirst\"" : "\"targetFirst\"") +
           [&] {
               std::string o = ",\"exprStmt\":{\"discardPrefix\":" + json::quote(spec.exprStmtDiscardPrefix) + ",\"parenIfStarts\":[";
               for (std::size_t i = 0; i < spec.exprStmtParenIfStarts.size(); ++i) { if (i) o += ","; o += json::quote(spec.exprStmtParenIfStarts[i]); }
               return o + "]}";
           }() +
           [&] { // review r7 (each omitted when empty)
               std::string o;
               for (const auto& [key, v] : {std::pair<const char*, const std::vector<std::string>*>{"typeOnlyImports", &spec.typeOnlyImports},
                                            {"unboundImports", &spec.unboundImports}}) {
                   if (v->empty()) continue;
                   o += ",\"" + std::string(key) + "\":[";
                   for (std::size_t i = 0; i < v->size(); ++i) o += (i ? "," : "") + json::quote((*v)[i]);
                   o += "]";
               }
               return o;
           }() + gen + wa + an + tbls + escs + ids + "}";
}

} // namespace mintplayer::polyglot
