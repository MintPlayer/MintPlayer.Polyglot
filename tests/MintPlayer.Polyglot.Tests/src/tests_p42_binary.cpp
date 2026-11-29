// P42 (issue #83) slice 2: std.binary (R1, D2/D3). T1.10–T1.12 of docs/prd/issue-83-dwg-library/PLAN.md §T:
// the per-target spelling of the Bytes surface and the bit casts, the per-use refusal of a missing binding,
// and that std.binary costs nothing where it is not used. The behaviour itself is pinned by the conformance
// programs (bytes_basic, bytes_bounds, binary_reader_*, binary_writer_roundtrip, float_bits, hex_text,
// file_bytes, std_shared_identity).

#include "test_support.hpp"

namespace {

const char* kBytesSrc =
    "import { Bytes } from \"std.binary\"\n"
    "fn poke(b: Bytes, i: i32): u8 {\n"
    "  b[i] = 7u8\n"
    "  return b[i]\n"
    "}\n"
    "fn make(n: i32): Bytes => Bytes(n)\n"
    "fn bits(x: f32): i32 => f32.toBits(x)\n"
    "fn back(b: i64): f64 => f64.fromBits(b)\n";

std::string manifestOf(const char* target) {
    std::string m;
    cli::readFile(cli::executablePath().parent_path() / "plugins" / target / "polyglot-plugin.json", m);
    return m;
}

std::string replaceAll(std::string s, const std::string& from, const std::string& to) {
    for (std::size_t at = 0; (at = s.find(from, at)) != std::string::npos; at += to.size())
        s.replace(at, from.size(), to);
    return s;
}

} // namespace

void run_p42_binary() {
    // ---- T1.10: the spelling per target ----
    // C# keeps the native byte[] (its subscript and `new byte[n]` already throw the std Error); the other three
    // call a checked helper, which only a use pulls in.
    {
        EmitResult cs = compile(kBytesSrc, findTarget("csharp"));
        const std::string c = allCode(cs);
        check(cs.ok && has(c, "byte[] b") && has(c, "b[i] = ") && has(c, "return b[i];") && has(c, "new byte[n]"),
              "P42 T1.10: C# Bytes is byte[] with the native subscript and array creation");
        check(has(c, "global::System.BitConverter.SingleToInt32Bits(x)") &&
                  has(c, "global::System.BitConverter.Int64BitsToDouble(b)"),
              "P42 T1.10: C# bit casts are BitConverter's");
    }
    {
        // Over simple operands (locals, `this`, literals, plain fields) TS inlines the bounds compare — the binding's
        // `simple` template; S7b measured the helper call at ~2x the inline compare in a Chrome Worker's raw loop.
        EmitResult ts = compile(kBytesSrc, findTarget("typescript"));
        const std::string c = allCode(ts);
        check(ts.ok && has(c, "b: Uint8Array") && has(c, "(b[i] = ") &&
                  has(c, ", (i >>> 0) < b.length || __pgByteOob())") &&
                  has(c, "((i >>> 0) < b.length ? b[i]! : __pgByteOob())") && has(c, "__pgBytesNew(n)") &&
                  has(c, "function __pgByteOob(): never"),
              "P42 T1.10: TS Bytes is Uint8Array; get/set over simple operands inline the bounds compare");
        // An operand that is not simple would be evaluated twice by the inline form, so it takes the helper.
        EmitResult other = compile("import { Bytes } from \"std.binary\"\n"
                                   "fn next(b: Bytes, i: i32): u8 => b[i + 1]\n"
                                   "fn put(b: Bytes, i: i32) { b[i + 1] = 1u8 }\n"
                                   "fn val(b: Bytes, i: i32) { b[i] = (u8)(i & 255) }\n",
                                   findTarget("typescript"));
        const std::string o = allCode(other);
        // `i + 1` is an i32 add, so TS wraps it (`| 0`): the index is a computed expression either way.
        check(other.ok && has(o, "__pgByteAt(b, (i + 1 | 0))") && has(o, "__pgByteSet(b, (i + 1 | 0), ") &&
                  has(o, "(b[i] = ") && has(o, "function __pgByteAt("),
              "P42 T1.10: a computed index takes the TS helper; a computed value alone keeps the inline set");
        // Slice 2 review: the inline set reads the receiver and the index again after the value has run. A value
        // that could change them (here a call that bumps the field) has them evaluated into temps first, so the
        // check tests the slot the store used, and the store stays inline.
        EmitResult order = compile("import { Bytes } from \"std.binary\"\n"
                                   "class W {\n"
                                   "  var data: Bytes = Bytes(4)\n"
                                   "  var pos: i32 = 0\n"
                                   "  fn take(): u8 {\n    this.pos = this.pos + 1\n    return 7u8\n  }\n"
                                   "  fn put() {\n    this.data[this.pos] = this.take()\n  }\n"
                                   "}\n",
                                   findTarget("typescript"));
        const std::string w = allCode(order);
        check(order.ok && has(w, "= this.data;") && has(w, "= this.pos;") && has(w, "] = this.take(), (__c") &&
                  !has(w, "(this.data[this.pos] = "),
              "P42 slice 2 review: an impure value hoists the inline TS store's receiver and index into temps");
        // The C# store is native (`a[i] = v` names the slot before the value), so nothing is hoisted there.
        EmitResult orderCs = compile("import { Bytes } from \"std.binary\"\n"
                                     "class W {\n"
                                     "  var data: Bytes = Bytes(4)\n"
                                     "  var pos: i32 = 0\n"
                                     "  fn take(): u8 {\n    this.pos = this.pos + 1\n    return 7u8\n  }\n"
                                     "  fn put() {\n    this.data[this.pos] = this.take()\n  }\n"
                                     "}\n",
                                     findTarget("csharp"));
        const std::string wc = allCode(orderCs);
        check(orderCs.ok && (has(wc, "this.data[this.pos] = this.take();") || has(wc, "data[pos] = take();")),
              "P42 slice 2 review: the C# store stays native");
        check(has(c, "__pgF32ToBits(x)") && has(c, "__pgF64FromBits(b)") &&
                  has(c, "const __pgBitsView = new DataView(new ArrayBuffer(8))"),
              "P42 T1.10: TS bit casts go through one scratch DataView");
    }
    {
        EmitResult py = compile(kBytesSrc, findTarget("python"));
        const std::string c = allCode(py);
        check(py.ok && has(c, "_pg_byte_set(b, i, ") && has(c, "_pg_byte_at(b, i)") && has(c, "_pg_bytes_new(n)") &&
                  has(c, "def _pg_byte_at("),
              "P42 T1.10: Python Bytes is a bytearray behind the checked helpers");
        check(has(c, "_PG_STRUCT.unpack('<i', _PG_STRUCT.pack('<f', x))[0]") &&
                  has(c, "_PG_STRUCT.unpack('<d', _PG_STRUCT.pack('<q', b))[0]"),
              "P42 T1.10: Python bit casts are struct pack/unpack");
    }
    {
        EmitResult php = compile(kBytesSrc, findTarget("php"));
        const std::string c = allCode(php);
        check(php.ok && has(c, "__pg_byte_set($b, $i, ") && has(c, "__pg_byte_at($b, $i)") &&
                  has(c, "__pg_bytes_new($n)") && has(c, "function __pg_byte_at("),
              "P42 T1.10: PHP Bytes is an ArrayObject behind the checked helpers");
        check(has(c, "__pg_f32bits($x)") && has(c, "unpack('e', pack('P', $b))[1]"),
              "P42 T1.10: PHP bit casts are pack/unpack");
    }
    // The multi-byte reads and the block copy are std.binary's own code, so they appear in its file (C#: inline,
    // and only what the program reaches — a reader never reaches the writer's copy).
    {
        const char* reader = "import { Bytes, BinaryReader } from \"std.binary\"\n"
                             "fn first(b: Bytes): u32 => BinaryReader(b).readU32BE()\n";
        EmitResult cs = compile(reader, findTarget("csharp"));
        check(cs.ok && has(allCode(cs), "global::System.Buffers.Binary.BinaryPrimitives.ReadUInt32BigEndian(") &&
                  has(allCode(cs), "__PgRt.U32(this.data, p, false)"),
              "P42 T1.10: C# reads through BinaryPrimitives behind one __PgRt helper per width");
        EmitResult ts = compile(reader, findTarget("typescript"));
        const std::string tsStd = moduleCode(ts, "__polyglot_std_binary");
        check(ts.ok && has(tsStd, "__pgGetU32(this.data, p, false)") && has(tsStd, "function __pgGetU32(") &&
                  has(tsStd, ".set(") && has(tsStd, ".subarray("),
              "P42 T1.10: TS reads by byte assembly and copies with set(subarray())");
        EmitResult py = compile(reader, findTarget("python"));
        check(py.ok && has(moduleCode(py, "__polyglot_std_binary"), "_pg_bin_get(self.data, p, False, 'I')"),
              "P42 T1.10: Python reads through struct.unpack_from");
        EmitResult php = compile(reader, findTarget("php"));
        const std::string phpStd = moduleCode(php, "__polyglot_std_binary");
        check(php.ok && has(phpStd, "__pg_bin_uint($this->data, $p, 4, false)") &&
                  has(phpStd, "class_exists(__NAMESPACE__.'\\\\BinaryReader', false)"),
              "P42 T1.10: PHP assembles integers itself and guards the std classes with class_exists");
    }

    // ---- T1.11: a binding missing from a manifest is refused where it is used, naming the key ----
    // (The design said "fails load"; std keys are checked per use, so a plugin can lag a std addition and still
    // build every program that does not touch it. The refusal names the key and the target either way.)
    {
        std::string ts = replaceAll(manifestOf("typescript"), "\"name\": \"typescript\"", "\"name\": \"p42ts\"");
        const std::string fillKey = "\"Bytes.fill\": \"$this.fill($0)\",";
        const bool present = has(ts, fillKey);
        ts = replaceAll(ts, fillKey, "");
        std::string err;
        check(present && loadBackend(ts, err), "P42 T1.11: a manifest without Bytes.fill still loads");
        BackendHandle lagging = findTarget("p42ts");
        EmitResult uses = compile("import { Bytes } from \"std.binary\"\nfn f(b: Bytes) { b.fill(0u8) }\n", lagging);
        bool named = false;
        for (const auto& d : uses.diagnostics)
            named = named || (has(d.message, "'Bytes.fill' has no binding for target 'p42ts'"));
        check(!uses.ok && named, "P42 T1.11: using Bytes.fill on that target is refused, naming the key");
        EmitResult other = compile("import { Bytes } from \"std.binary\"\nfn f(b: Bytes): i32 => b.length\n", lagging);
        check(other.ok, "P42 T1.11: a program that does not use the missing key still compiles");
    }
    // A binding's `simple` form is a template string; anything else fails the load, naming the key.
    {
        std::string ts = replaceAll(manifestOf("typescript"), "\"name\": \"typescript\"", "\"name\": \"p42ts2\"");
        const std::string simple = "\"simple\": \"(($0 >>> 0) < $this.length ? $this[$0]! : __pgByteOob())\"";
        const bool present = has(ts, simple);
        ts = replaceAll(ts, simple, "\"simple\": 5");
        std::string err;
        check(present && !loadBackend(ts, err) && has(err, "'Bytes.get': 'simple' must be a template string"),
              "P42: a non-string 'simple' binding form fails the load, naming the key");
    }

    // ---- T1.12: std.binary costs nothing where it is not used ----
    {
        EmitResult none = compile("fn f(): i32 => 1\n", findTarget("typescript"));
        check(none.ok && moduleCode(none, "__polyglot_std_binary").empty() && !has(allCode(none), "Uint8Array") &&
                  !has(allCode(none), "BinaryReader"),
              "P42 T1.12: a program without std.binary emits none of it");
        // std.io links std.binary (readBytes/writeBytes take Bytes), but linking alone writes no file for it.
        for (const char* t : {"typescript", "python", "php"}) {
            EmitResult io = compileStd("fn f(): i32 => 1\n", findTarget(t));
            check(io.ok && moduleCode(io, "__polyglot_std_binary").empty() && !has(allCode(io), "class BinaryReader") &&
                      !moduleCode(io, "__polyglot_std_io").empty(),
                  std::string("P42 T1.12: std.io alone writes no std.binary file on ") + t);
        }
        EmitResult cs = compileStd("fn f(): i32 => 1\n", findTarget("csharp"));
        check(cs.ok && !has(allCode(cs), "class BinaryReader") && !has(allCode(cs), "__PgRt.U32"),
              "P42 T1.12: C# with std.io alone emits no std.binary class or helper");
        // Using one Bytes member pulls its helper in, and only that one.
        EmitResult one = compile("import { Bytes } from \"std.binary\"\nfn f(n: i32): Bytes => Bytes(n)\n",
                                 findTarget("typescript"));
        check(one.ok && has(one.code, "function __pgBytesNew(") && !has(one.code, "function __pgGetU32(") &&
                  !has(one.code, "__pgBitsView"),
              "P42 T1.12: one Bytes use emits its own helper and not the reader's");
    }

    // C# spells no suffix for the sub-32 integers, so a literal-initialized local declares its type (manifest
    // table typedLiteralLocals): `var w = 4660` was an int and `w.toHex()` failed with CS1503.
    {
        EmitResult cs = compile("fn f(): string {\n  let w = 4660u16\n  var b = -3i8\n  let n = 7\n  return w.toHex() + b.toHex() + n.toHex()\n}\n",
                                findTarget("csharp"));
        check(cs.ok && has(cs.code, "ushort w = 4660;") && has(cs.code, "sbyte b = ") && has(cs.code, "var n = 7;"),
              "P42: a C# sub-32 literal local declares its type; an i32 one stays var");
    }
}
