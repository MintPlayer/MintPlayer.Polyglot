#include "mintplayer/polyglot/polyglot.hpp"

#include <algorithm>
#include <atomic>
#include <cctype>
#include <chrono>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <sstream>
#include <tuple>
#include <unordered_set>

#include "mintplayer/polyglot/ast.hpp"
#include "mintplayer/polyglot/backend.hpp"
#include "mintplayer/polyglot/capability.hpp"
#include "mintplayer/polyglot/declkey.hpp"
#include "mintplayer/polyglot/lexer.hpp"
#include "mintplayer/polyglot/lower.hpp"
#include "mintplayer/polyglot/parse_cache.hpp"
#include "mintplayer/polyglot/parser.hpp"
#include "mintplayer/polyglot/pg_printer.hpp"
#include "mintplayer/polyglot/reachability.hpp"
#include "mintplayer/polyglot/sema.hpp"
#include "mintplayer/polyglot/std_generated.hpp"
#include "mintplayer/polyglot/unicode.hpp"
#include "mintplayer/polyglot/unicode_ident.hpp"

namespace mintplayer::polyglot {

namespace {

// P43 D18 / D13: an identifier spelled from a folder or file name (a namespace segment or module class, a dotted import
// segment), under a target's manifest rule: ASCII letters, digits (not first) and `_` always; past ASCII, nothing
// ("ascii"), the ECMA-334 categories ("unicodeCategories", C#), XID_Start/XID_Continue ("unicodeXid", Python) or any
// byte from 0x80 up ("bytes", PHP). Ill-formed UTF-8 never qualifies.
bool isTargetIdentifier(const std::string& s, const std::string& rule) {
    if (s.empty()) return false;
    bool first = true;
    for (std::size_t i = 0; i < s.size();) {
        const unsigned char c = static_cast<unsigned char>(s[i]);
        if (c < 0x80) {
            if (!(std::isalpha(c) || c == '_' || (!first && std::isdigit(c)))) return false;
            ++i;
        } else if (rule == "bytes") {
            ++i;
        } else {
            char32_t cp = 0;
            if (!unicode::decodeUtf8(s, i, cp)) return false;
            if (rule == "unicodeCategories") {
                if (!(first ? unicode::isIdStartNonAscii(cp) : unicode::isIdPartNonAscii(cp))) return false;
            } else if (rule == "unicodeXid") {
                if (!(first ? unicode::isXidStartNonAscii(cp) : unicode::isXidContinueNonAscii(cp))) return false;
            } else {
                return false; // "ascii"
            }
        }
        first = false;
    }
    return true;
}

// First-party std modules, written in .pg and bound to each target via per-target FFI templates
// (extern class + `actual(target) extern("…")` arms). `List<T>` maps to System.Collections.Generic.List
// in C# and a native array in TS; the literal/index/for-in syntax is handled by the compiler, the
// operations by these bindings. `$this` is the receiver; `$0` the first argument.
const char* STD_COLLECTIONS = R"PG(
extern class List<T> {
  type {
  }
  constructor() {
  }
  let count: i32 {
  }
  fn add(item: T) {
  }
  fn clear() {
  }
  fn removeAll(pred: (T) => bool) {
  }
  fn __pgRemoveAt(index: i32) {
  }
  fn __pgInsert(index: i32, item: T) {
  }
  fn __pgRemoveRange(start: i32, count: i32) {
  }
  fn __pgDropLast() {
  }
  // P45 D5 (issues #111, #114): the range checks and their messages are written once, here. The natives disagree on a
  // bad index: splice, array_splice and Python's pop count from the end, and JS and PHP clamp.
  fn removeAt(index: i32) {
    let n = this.count
    if index < 0 || index >= n {
      throw Error("removeAt: index ${index} is out of range for length ${n}")
    }
    this.__pgRemoveAt(index)
  }
  fn removeLast(): T {
    let n = this.count
    if n == 0 {
      throw Error("removeLast: the list is empty")
    }
    let last = this[n - 1]
    this.__pgDropLast()
    return last
  }
  fn insert(index: i32, item: T) {
    let n = this.count
    if index < 0 || index > n {
      throw Error("insert: index ${index} is out of range for length ${n}")
    }
    this.__pgInsert(index, item)
  }
  fn removeRange(start: i32, count: i32) {
    let n = this.count
    if start < 0 || count < 0 || start > n - count {
      throw Error("removeRange: ${count} item(s) from index ${start} is out of range for length ${n}")
    }
    this.__pgRemoveRange(start, count)
  }
  // The count is read first, so `xs.addAll(xs)` doubles the list.
  fn addAll(items: List<T>) {
    let n = items.count
    for i in 0..n {
      this.add(items[i])
    }
  }
  // `n` slots that all hold `value`: a class instance is shared by every slot, on every target.
  static fn filled<U>(n: i32, value: U): List<U> {
    if n < 0 {
      throw Error("filled: ${n} is not a valid length")
    }
    let out = List<U>()
    for i in 0..n {
      out.add(value)
    }
    return out
  }
}
// P40 B4: the Map key marker. Satisfied only by `string` and the integer scalars (sema's satisfiesBound) —
// the key types every target's native dictionary hashes by value, identically. Compile-time-only: erased
// from every target's generics spelling, like INumber.
extern class IMapKey { }
// An insertion-ordered dictionary. `V` must not be nullable (`get` returns `V?`, so a stored null would be
// indistinguishable from an absent key — `has` is the escape hatch). `keys()`/`values()` are SNAPSHOTS in
// insertion order: mutating a map while iterating it differs on every target, so a Map is not directly
// `for`-iterable. Re-setting an existing key keeps its position; remove + set moves it to the end.
extern class Map<K: IMapKey, V> {
  type {
  }
  constructor() {
  }
  let count: i32 {
  }
  fn get(key: K): V? {
  }
  fn set(key: K, value: V) {
  }
  fn has(key: K): bool {
  }
  fn remove(key: K): bool {
  }
  fn keys(): List<K> {
  }
  fn values(): List<V> {
  }
}
// P45 D7 (issue #111): the map without an order. C#'s ordered map removes in O(n); this one is a Dictionary there, and
// removes in O(1) on every target. The targets would enumerate it in different orders, so nothing here shows one: no
// `keys()`, no `values()`, no `for`. The keys are Map's.
extern class HashMap<K: IMapKey, V> {
  type {
  }
  constructor() {
  }
  let count: i32 {
  }
  fn get(key: K): V? {
  }
  fn set(key: K, value: V) {
  }
  fn has(key: K): bool {
  }
  fn remove(key: K): bool {
  }
  fn clear() {
  }
}
// P42 R6 (D14): an insertion-ordered set, written in .pg over Map<T, bool>, so it inherits Map's pinned order
// (re-adding a removed item puts it last), its key restriction (IMapKey) and PHP's key handling.
class Set<T: IMapKey> {
  private var items: Map<T, bool> = Map<T, bool>()
  let count: i32 => this.items.count
  // false when the item was already present (the set is unchanged).
  fn add(item: T): bool {
    if this.items.has(item) {
      return false
    }
    this.items.set(item, true)
    return true
  }
  fn has(item: T): bool => this.items.has(item)
  // false when the item was absent.
  fn remove(item: T): bool => this.items.remove(item)
  fn clear() {
    this.items = Map<T, bool>()
  }
  // A snapshot, in insertion order.
  fn toList(): List<T> => this.items.keys()
}
// P42 R6: a FIFO queue over List<T> with a head index (TS has no native queue, and shifting an array is O(n)).
// When the head passes half the list, the live items move to a new list: amortised O(1) per operation.
class Queue<T> {
  private var items: List<T> = List<T>()
  private var head: i32 = 0
  let count: i32 => this.items.count - this.head
  fn isEmpty(): bool => this.items.count == this.head
  fn enqueue(item: T) {
    this.items.add(item)
  }
  // null when the queue is empty.
  fn dequeue(): T? {
    if this.head >= this.items.count {
      return null
    }
    let item = this.items[this.head]
    this.head += 1
    if this.head * 2 > this.items.count {
      this.items = this.toList()
      this.head = 0
    }
    return item
  }
  // null when the queue is empty.
  fn peek(): T? {
    if this.head >= this.items.count {
      return null
    }
    return this.items[this.head]
  }
  fn clear() {
    this.items = List<T>()
    this.head = 0
  }
  // A snapshot, front first.
  fn toList(): List<T> {
    let out = List<T>()
    var i = this.head
    while i < this.items.count {
      out.add(this.items[i])
      i += 1
    }
    return out
  }
}
)PG";

// std.io — filesystem access bound per target via the capability mechanism (expect + per-target actual).
// A top-level `actual` `extern("…")` is emitted verbatim, so the template references the function's
// parameters BY NAME (`path`, `content`) — they emit unchanged to both targets. Unit-returning bindings
// use a block body `{ extern("…") }` (an `=> extern` expression-body would expect a value). File IO is not
// on the §3.B refuse-list, so it's permitted. `readBytes`/`writeBytes` (P42 R1) take std.binary's `Bytes`, so
// this module links std.binary: its names share every std.io closure's namespace (SPEC §11), but it gets no
// output file unless something reaches it (moveStdModulesOutOfPrelude).
const char* STD_IO = R"PG(
import { Bytes } from "std.binary"

expect fn print<T>(x: T)

expect fn readText(path: string): string

expect fn writeText(path: string, content: string)

expect fn appendText(path: string, content: string)

expect fn fileExists(path: string): bool

expect fn deleteFile(path: string)

expect fn readBytes(path: string): Bytes

expect fn writeBytes(path: string, data: Bytes)
)PG";

// std.math — the Math namespace as a native-backed `extern class` (preserving the `Math.sqrt(x)` / `Math.PI`
// surface). sqrt/ln/floor/ceil are f64; min/max/abs are generic and CALL-SITE-INLINED (a generic C#
// Math.Min over unconstrained T wouldn't compile, so the binding substitutes the concrete-typed args at
// each call). The TS min/max/abs use single-eval IIFE templates that work for both `number` and `bigint`
// (the `a - a` zero is type-agnostic). PI/E are bound consts. `isNaN` (P40 review B11) is exact everywhere and
// replaces the `v != v` idiom, which the checker refuses as a self-comparison.
// Determinism (§3.D): only sqrt is correctly-rounded/reproducible across targets. The TRANSCENDENTAL tier
// (sin/cos/tan/asin/acos/atan/atan2, sinh/cosh/tanh, exp/log/ln/log2/log10, pow) is a documented
// BEST-EFFORT tier — available on every target, but results may differ by <=1 ULP across the .NET JIT and a
// JS/Python/PHP runtime. Code that needs cross-target identity must use + - * / sqrt (or a future fixed-point
// std type), NOT these. Most members are plain 1:1 bound statics (no emulation). `sign` and `clamp` are the
// exception (P28): they are NOT 1:1 to any native primitive — `sign` is emitted from a type-preserving
// operator template (x>0 ? 1 : x<0 ? -1 : x-x) precisely because the natives diverge (C# Math.Sign throws on
// NaN, JS returns NaN, Python/PHP have none), and `clamp` from min(max(..)) — so both live in the reproducible
// + - * / sqrt tier (only subtraction + comparison), integer-in/integer-out. `cbrt` stays omitted (absent on
// PHP and Python<3.11 — a faithful add would need §3.C-documented emulation).
const char* STD_MATH = R"PG(
extern class Math {
  const PI: f64 {
  }
  const E: f64 {
  }
  static fn sqrt(x: f64): f64 {
  }
  static fn isNaN(x: f64): bool {
  }
  static fn ln(x: f64): f64 {
  }
  static fn log(x: f64): f64 {
  }
  static fn log2(x: f64): f64 {
  }
  static fn log10(x: f64): f64 {
  }
  static fn exp(x: f64): f64 {
  }
  static fn pow(x: f64, y: f64): f64 {
  }
  static fn sin(x: f64): f64 {
  }
  static fn cos(x: f64): f64 {
  }
  static fn tan(x: f64): f64 {
  }
  static fn asin(x: f64): f64 {
  }
  static fn acos(x: f64): f64 {
  }
  static fn atan(x: f64): f64 {
  }
  static fn atan2(y: f64, x: f64): f64 {
  }
  static fn sinh(x: f64): f64 {
  }
  static fn cosh(x: f64): f64 {
  }
  static fn tanh(x: f64): f64 {
  }
  static fn asinh(x: f64): f64 {
  }
  static fn acosh(x: f64): f64 {
  }
  static fn atanh(x: f64): f64 {
  }
  static fn trunc(x: f64): f64 {
  }
  static fn floor(x: f64): f64 {
  }
  static fn ceil(x: f64): f64 {
  }
  // As .NET defines them on every target: a NaN on either side gives NaN, and -0 is smaller than +0 (P45 D3).
  static fn min<T: INumber>(a: T, b: T): T {
  }
  static fn max<T: INumber>(a: T, b: T): T {
  }
  static fn abs<T: INumber>(x: T): T {
  }
  // signum, type-preserving (i32 in -> i32 out, f64 -> f64). Emitted from an operator template, NOT each
  // target's native `sign` (which returns int and/or diverges on NaN) — so it stays in the reproducible tier
  // and NaN -> NaN (via the x-x identity) on every target. See §3.D.
  static fn sign<T: INumber>(x: T): T {
  }
  // clamp x into [lo, hi], type-preserving. min(max(x, lo), hi); reproducible (comparison only). Assumes
  // lo <= hi (caller's contract — no runtime check, following C#'s Math.Clamp which throws only on lo > hi).
  static fn clamp<T: INumber>(x: T, lo: T, hi: T): T {
  }
  // round-to-nearest, type-preserving (f32 in -> f32 out, f64 -> f64). Generic covers both float widths, so
  // no overload is needed. C# `Math.Round` has only a `double` overload, so the result is cast back to `$T`
  // (the inferred return type: `float`/`double`). Halfway cases go to the even neighbour on every target, .NET's
  // default; TS and PHP carry shims (pinned by round_half.pg and math_round_modes.pg).
  static fn round<T: INumber>(x: T): T {
  }
  // Nearest, halfway cases away from zero (P45 D4). `floor(x + 0.5)` is wrong for 0.49999999999999994 and above 2^52,
  // so the fraction is compared instead. A value of 2^52 or more has none.
  static fn roundHalfAwayFromZero(x: f64): f64 {
    if Math.isNaN(x) || x == 0.0 || x >= 4503599627370496.0 || x <= -4503599627370496.0 {
      return x
    }
    let a = if x < 0.0 { -x } else { x }
    let t = Math.floor(a)
    let m = if a - t >= 0.5 { t + 1.0 } else { t }
    return if x < 0.0 { -m } else { m }
  }
  // The exact product of two i64 values, which never overflows (P45 D13).
  static fn bigMul(a: i64, b: i64): i128 => (i128)a * (i128)b
  // The sign of a * b - c * d, exactly, although each product may need 128 bits (P45 D10). |a| / |d| is compared with
  // |c| / |b| as continued fractions: only `/` and `%`, so no intermediate is larger than an operand.
  static fn compareProducts(a: i64, b: i64, c: i64, d: i64): i32 {
    let min = -9223372036854775807i64
    if a < min || b < min || c < min || d < min {
      throw Error("compareProducts: the smallest i64 is out of range")
    }
    let left = Math.sign(a) * Math.sign(b)
    let right = Math.sign(c) * Math.sign(d)
    if left != right {
      return if left > right { 1 } else { -1 }
    }
    if left == 0i64 {
      return 0
    }
    var n1 = Math.abs(a)
    var d1 = Math.abs(d)
    var n2 = Math.abs(c)
    var d2 = Math.abs(b)
    var s = if left > 0i64 { 1 } else { -1 }
    while true {
      let q1 = n1 / d1
      let q2 = n2 / d2
      if q1 != q2 {
        return if q1 > q2 { s } else { 0 - s }
      }
      let r1 = n1 % d1
      let r2 = n2 % d2
      if r1 == 0i64 || r2 == 0i64 {
        if r1 == r2 {
          return 0
        }
        return if r2 == 0i64 { s } else { 0 - s }
      }
      n1 = d1
      d1 = r1
      n2 = d2
      d2 = r2
      s = 0 - s
    }
  }
}
)PG";

// std.strings — the ordinal string library (P40 B3). Three layers:
//   * plain bound extensions (`len`, `startsWith`, `trimAscii`, …): one per-target template each, no guard
//     needed (nothing is out of range);
//   * unchecked PRIMITIVES (`__pg…`): per-target templates that assume valid arguments. The `__pg` prefix is
//     refused in user code, and the guards below only ever pass plain identifiers, so a template that reads
//     an argument twice never double-evaluates;
//   * the GUARDS, written once here in .pg: the range/argument checks and their Error messages are the same
//     source on every target, so the four plugins cannot drift. They emit as `_pg_<name>` (lowering).
// Every index is a UTF-16 code unit on every target (SPEC §9, D2/D15): C#/TS natively, Python and PHP through
// their `utf16Strings:index` helpers. Every comparison is ordinal (C# binds the `StringComparison.Ordinal`
// overloads; no culture-sensitive call). toUpper / toLower are the published BEST-EFFORT tier (P40 A3);
// toUpperAscii / toLowerAscii are identical everywhere. `split` returns a `List<string>`, so this module
// imports std.collections itself (S18) — visible to this module only (D16): a user who names `List` imports
// std.collections too.
const char* STD_STRINGS = R"PG(
import "std.collections"

extension fn string.isEmpty(): bool {
}
extension fn string.len(): i32 {
}
extension fn string.toUpper(): string {
}
extension fn string.toLower(): string {
}
extension fn string.toUpperAscii(): string {
}
extension fn string.toLowerAscii(): string {
}
extension fn string.codePoints(): Iterable<string> {
}
extension fn string.toI32(): i32 {
  return i32.parse(this)
}
extension fn string.startsWith(prefix: string): bool {
}
extension fn string.endsWith(suffix: string): bool {
}
extension fn string.contains(needle: string): bool {
}
extension fn string.trimAscii(): string {
}

expect fn compareOrdinal(a: string, b: string): i32

extension fn string.__pgCharAt(index: i32): string {
}
extension fn string.__pgCodePointAt(index: i32): i32 {
}
extension fn string.__pgSubstring(start: i32, end: i32): string {
}
extension fn string.__pgIndexOf(needle: string, from: i32): i32 {
}
extension fn string.__pgReplaceAll(needle: string, replacement: string): string {
}
extension fn string.__pgSplit(separator: string): List<string> {
}

extern class string {
  static fn __pgFromCodePoint(cp: i32): string {
  }
  static fn fromCodePoint(cp: i32): string {
    if cp < 0 || cp > 0x10FFFF || (cp >= 0xD800 && cp <= 0xDFFF) {
      throw Error("fromCodePoint: ${cp} is not a Unicode scalar value")
    }
    return string.__pgFromCodePoint(cp)
  }
}

extension fn string.charAt(index: i32): string {
  let n = this.len()
  if index < 0 || index >= n {
    throw Error("charAt: index ${index} is out of range for length ${n}")
  }
  return this.__pgCharAt(index)
}

extension fn string.codePointAt(index: i32): i32 {
  let n = this.len()
  if index < 0 || index >= n {
    throw Error("codePointAt: index ${index} is out of range for length ${n}")
  }
  return this.__pgCodePointAt(index)
}

extension fn string.substring(start: i32, end: i32): string {
  let n = this.len()
  if start < 0 || end > n || start > end {
    throw Error("substring: range [${start}, ${end}) is out of range for length ${n}")
  }
  return this.__pgSubstring(start, end)
}

extension fn string.indexOf(needle: string, from: i32 = 0): i32 {
  let n = this.len()
  if from < 0 || from > n {
    throw Error("indexOf: start ${from} is out of range for length ${n}")
  }
  return this.__pgIndexOf(needle, from)
}

extension fn string.replaceAll(needle: string, replacement: string): string {
  if needle.isEmpty() {
    throw Error("replaceAll: the needle is empty")
  }
  return this.__pgReplaceAll(needle, replacement)
}

extension fn string.split(separator: string): List<string> {
  if separator.isEmpty() {
    throw Error("split: the separator is empty")
  }
  return this.__pgSplit(separator)
}
)PG";

// std.binary — binary data (P42 R1, D2/D3). The same three layers as std.strings:
//   * `Bytes`, a fixed-length byte buffer bound per target (C# `byte[]`, TS `Uint8Array`, Python `bytearray`,
//     PHP an `\ArrayObject` of ints). `b[i]` is checked everywhere and fails with .NET's own texts, so the four
//     targets print the same message: C# keeps the native subscript and `new byte[n]` (whose exceptions ARE the
//     std `Error`), the other three call a checked helper that throws those texts;
//   * unchecked primitives (`__pg…`) the guards below call with plain identifiers once the range is proven:
//     the block copy and slice, and one native read per multi-byte width (S7: a value costs one check);
//   * the guards and the reader/writer, written once here in .pg, so the range checks, the messages, the
//     growth rule and the integer assembly cannot drift between the plugins.
// `position` is a plain field (PHP has no property setters): a reader validates it at the next read, and a
// writer writing past its end zero-fills the gap. A writer holds at most 2^30 bytes.
const char* STD_BINARY = R"PG(
import { List } from "std.collections"

extern class Bytes {
  type {
  }
  constructor(n: i32) {
  }
  let length: i32 {
  }
  operator fn get(i: i32): u8 {
  }
  operator fn set(i: i32, v: u8) {
  }
  fn fill(value: u8) {
  }
  fn toList(): List<u8> {
  }
  static fn fromList(xs: List<u8>): Bytes {
  }
  fn __pgCopyTo(target: Bytes, targetOffset: i32, sourceOffset: i32, count: i32) {
  }
  fn __pgSlice(start: i32, end: i32): Bytes {
  }
  fn __pgU16(pos: i32, le: bool): u16 {
  }
  fn __pgU32(pos: i32, le: bool): u32 {
  }
  fn __pgU64(pos: i32, le: bool): u64 {
  }
  fn __pgF32(pos: i32, le: bool): f32 {
  }
  fn __pgF64(pos: i32, le: bool): f64 {
  }
  fn copyTo(target: Bytes, targetOffset: i32, sourceOffset: i32, count: i32) {
    let n = this.length
    let m = target.length
    if count < 0 || sourceOffset < 0 || targetOffset < 0 || sourceOffset > n - count || targetOffset > m - count {
      throw Error("copyTo: ${count} byte(s) from offset ${sourceOffset} of ${n} to offset ${targetOffset} of ${m} is out of range")
    }
    this.__pgCopyTo(target, targetOffset, sourceOffset, count)
  }
  fn slice(start: i32, end: i32): Bytes {
    let n = this.length
    if start < 0 || end > n || start > end {
      throw Error("slice: range [${start}, ${end}) is out of range for length ${n}")
    }
    return this.__pgSlice(start, end)
  }
}

class BinaryReader {
  let data: Bytes
  var position: i32
  constructor(data: Bytes) {
    this.data = data
    this.position = 0
  }
  let length: i32 => this.data.length
  let remaining: i32 => this.data.length - this.position
  fn _pg_take(n: i32): i32 {
    let p = this.position
    let len = this.data.length
    if n < 0 || p < 0 || p > len - n {
      throw Error("BinaryReader: cannot read ${n} byte(s) at position ${p} of ${len}")
    }
    this.position = p + n
    return p
  }
  fn readU8(): u8 {
    let p = this._pg_take(1)
    return this.data[p]
  }
  fn readI8(): i8 {
    return (i8)this.readU8()
  }
  fn readU16(): u16 {
    let p = this._pg_take(2)
    return this.data.__pgU16(p, true)
  }
  fn readU16BE(): u16 {
    let p = this._pg_take(2)
    return this.data.__pgU16(p, false)
  }
  fn readI16(): i16 {
    return (i16)this.readU16()
  }
  fn readI16BE(): i16 {
    return (i16)this.readU16BE()
  }
  fn readU32(): u32 {
    let p = this._pg_take(4)
    return this.data.__pgU32(p, true)
  }
  fn readU32BE(): u32 {
    let p = this._pg_take(4)
    return this.data.__pgU32(p, false)
  }
  fn readI32(): i32 {
    return (i32)this.readU32()
  }
  fn readI32BE(): i32 {
    return (i32)this.readU32BE()
  }
  fn readU64(): u64 {
    let p = this._pg_take(8)
    return this.data.__pgU64(p, true)
  }
  fn readU64BE(): u64 {
    let p = this._pg_take(8)
    return this.data.__pgU64(p, false)
  }
  fn readI64(): i64 {
    return (i64)this.readU64()
  }
  fn readI64BE(): i64 {
    return (i64)this.readU64BE()
  }
  fn readF32(): f32 {
    let p = this._pg_take(4)
    return this.data.__pgF32(p, true)
  }
  fn readF32BE(): f32 {
    let p = this._pg_take(4)
    return this.data.__pgF32(p, false)
  }
  fn readF64(): f64 {
    let p = this._pg_take(8)
    return this.data.__pgF64(p, true)
  }
  fn readF64BE(): f64 {
    let p = this._pg_take(8)
    return this.data.__pgF64(p, false)
  }
  fn readBytes(n: i32): Bytes {
    let p = this._pg_take(n)
    return this.data.__pgSlice(p, p + n)
  }
}

class BinaryWriter {
  var _pg_buf: Bytes
  var _pg_len: i32
  var position: i32
  constructor(capacity: i32 = 256) {
    if capacity < 0 || capacity > 1073741824 {
      throw Error("BinaryWriter: capacity ${capacity} is out of range [0, 1073741824]")
    }
    this._pg_buf = Bytes(capacity)
    this._pg_len = 0
    this.position = 0
  }
  let length: i32 => this._pg_len
  fn _pg_room(n: i32): i32 {
    let p = this.position
    if p < 0 || p > 1073741824 - n {
      throw Error("BinaryWriter: cannot write ${n} byte(s) at position ${p}")
    }
    let end = p + n
    var cap = this._pg_buf.length
    if end > cap {
      if cap < 16 {
        cap = 16
      }
      while cap < end {
        cap = cap * 2
      }
      let grown = Bytes(cap)
      this._pg_buf.__pgCopyTo(grown, 0, 0, this._pg_len)
      this._pg_buf = grown
    }
    if end > this._pg_len {
      this._pg_len = end
    }
    this.position = end
    return p
  }
  fn _pg_store(p: i32, v: u32, n: i32, le: bool) {
    var k = 0
    while k < n {
      var shift = 8 * k
      if !le {
        shift = 8 * (n - 1 - k)
      }
      this._pg_buf[p + k] = (u8)(v >> shift)
      k += 1
    }
  }
  fn _pg_store64(v: u64, le: bool) {
    let p = this._pg_room(8)
    let lo = (u32)v
    let hi = (u32)(v >> 32)
    if le {
      this._pg_store(p, lo, 4, true)
      this._pg_store(p + 4, hi, 4, true)
    } else {
      this._pg_store(p, hi, 4, false)
      this._pg_store(p + 4, lo, 4, false)
    }
  }
  fn writeU8(v: u8) {
    let p = this._pg_room(1)
    this._pg_buf[p] = v
  }
  fn writeI8(v: i8) {
    this.writeU8((u8)v)
  }
  fn writeU16(v: u16) {
    this._pg_store(this._pg_room(2), (u32)v, 2, true)
  }
  fn writeU16BE(v: u16) {
    this._pg_store(this._pg_room(2), (u32)v, 2, false)
  }
  fn writeI16(v: i16) {
    this._pg_store(this._pg_room(2), (u32)(u16)v, 2, true)
  }
  fn writeI16BE(v: i16) {
    this._pg_store(this._pg_room(2), (u32)(u16)v, 2, false)
  }
  fn writeU32(v: u32) {
    this._pg_store(this._pg_room(4), v, 4, true)
  }
  fn writeU32BE(v: u32) {
    this._pg_store(this._pg_room(4), v, 4, false)
  }
  fn writeI32(v: i32) {
    this._pg_store(this._pg_room(4), (u32)v, 4, true)
  }
  fn writeI32BE(v: i32) {
    this._pg_store(this._pg_room(4), (u32)v, 4, false)
  }
  fn writeU64(v: u64) {
    this._pg_store64(v, true)
  }
  fn writeU64BE(v: u64) {
    this._pg_store64(v, false)
  }
  fn writeI64(v: i64) {
    this._pg_store64((u64)v, true)
  }
  fn writeI64BE(v: i64) {
    this._pg_store64((u64)v, false)
  }
  fn writeF32(v: f32) {
    this._pg_store(this._pg_room(4), (u32)f32.toBits(v), 4, true)
  }
  fn writeF32BE(v: f32) {
    this._pg_store(this._pg_room(4), (u32)f32.toBits(v), 4, false)
  }
  fn writeF64(v: f64) {
    this._pg_store64((u64)f64.toBits(v), true)
  }
  fn writeF64BE(v: f64) {
    this._pg_store64((u64)f64.toBits(v), false)
  }
  fn writeBytes(b: Bytes) {
    let n = b.length
    let p = this._pg_room(n)
    b.__pgCopyTo(this._pg_buf, p, 0, n)
  }
  fn toBytes(): Bytes {
    return this._pg_buf.__pgSlice(0, this._pg_len)
  }
}
)PG";

// std.encoding — text encodings with .NET's exact semantics (P42 R2, D6/D7). No native codec on any target:
// Node's TextDecoder, Python's and PHP's codecs all differ from .NET (ANALYSIS.md B4/B5), and a browser has no
// legacy encoder at all. So the algorithm is written ONCE here and runs over tables GENERATED from .NET 10
// (scripts/gen-encoding-tables.ps1 -> std_encoding_tables.cpp, one `std.encoding.cpNNN` module per code page,
// each importing only this module). The generator checks a C# model of exactly this code against .NET on every
// page before it writes, and writes the conformance goldens from native .NET.
//   * UTF-8: maximal-subpart U+FFFD on decode; a lone surrogate encodes as EF BF BD.
//   * UTF-16LE: a lone surrogate, either way, and an odd trailing byte are U+FFFD.
//   * ASCII (20127): a byte >= 0x80 decodes to '?'; every unit >= 0x80 encodes to '?' (a pair to "??").
//   * A code page: a lead byte with a byte after it takes the pair's table entry (an invalid pair is one
//     page-specific substitute, U+30FB on 932); encode is best-fit by default, `withReplacementFallback()` writes
//     '?' instead; a lone surrogate is '?', a pair "??" (or '?' where the table's flags say so).
//   * `decode` keeps a BOM; `skipBom` says how many bytes to skip. `withReplacementFallback` changes the
//     encoder only: decode is always the page's default decoder.
// Two raw primitives per target (`__pgCodec`): a string from scalar values, and a string's UTF-16 code units.
const char* STD_ENCODING = R"PG(
import { List } from "std.collections"
import { Bytes } from "std.binary"

extern class __pgCodec {
  static fn fromCodePoints(cps: List<i32>): string {
  }
  static fn units(s: string): List<i32> {
  }
}

// One code page's tables, unpacked at first use: the decode table on the first decode, the encode table (the
// decode table's first-wins inverse, corrected by the exceptions, plus the best-fit extras) on the first encode.
class _pg_CodeTable {
  let blob: string
  var _pg_decReady: bool = false
  var _pg_encReady: bool = false
  var _pg_raw: List<i32> = []
  var _pg_pos: i32 = 0
  var _pg_flags: i32 = 0
  var _pg_leads: List<i32> = []
  var _pg_rowOf: List<i32> = []
  var _pg_dec: List<i32> = []
  var _pg_enc: List<i32> = []
  constructor(blob: string) {
    this.blob = blob
  }
  fn _pg_byte(): i32 {
    let x = this._pg_raw[this._pg_pos]
    this._pg_pos = this._pg_pos + 1
    return x
  }
  fn _pg_varint(): i32 {
    var v = 0
    var shift = 0
    var more = true
    while more {
      let x = this._pg_byte()
      v = v | ((x & 127) << shift)
      more = x >= 128
      shift += 7
    }
    return v
  }
  fn _pg_entry(): i32 {
    let size = this._pg_byte()
    if size == 0 {
      return -1
    }
    var v = this._pg_byte()
    if size == 2 {
      v = (v << 8) | this._pg_byte()
    }
    return v
  }
  fn _pg_unpack() {
    let s = this.blob
    let n = __pgText.rawLen(s)
    var raw: List<i32> = []
    var acc = 0
    var bits = 0
    var i = 0
    while i < n {
      let c = __pgText.rawCode(s, i)
      var v = -1
      if c >= 65 && c <= 90 {
        v = c - 65
      } else if c >= 97 && c <= 122 {
        v = c - 71
      } else if c >= 48 && c <= 57 {
        v = c + 4
      } else if c == 43 {
        v = 62
      } else if c == 47 {
        v = 63
      }
      if v >= 0 {
        acc = ((acc << 6) | v) & 16777215
        bits += 6
        if bits >= 8 {
          bits -= 8
          raw.add((acc >> bits) & 255)
        }
      }
      i += 1
    }
    this._pg_raw = raw
    this._pg_pos = 0
  }
  fn _pg_loadDecode() {
    if !this._pg_decReady {
      this._pg_unpack()
      this._pg_flags = this._pg_varint()
      var rowOf: List<i32> = []
      var k = 0
      while k < 256 {
        rowOf.add(-1)
        k += 1
      }
      let leadCount = this._pg_varint()
      var leads: List<i32> = []
      var r = 0
      while r < leadCount {
        let lead = this._pg_byte()
        rowOf[lead] = r
        leads.add(lead)
        r += 1
      }
      let total = 256 + 256 * leadCount
      var dec: List<i32> = []
      var prev = -1
      while dec.count < total {
        let z = this._pg_varint()
        let run = this._pg_varint() + 1
        let first = prev + 1 + ((z >> 1) ^ (0 - (z & 1)))
        var j = 0
        while j < run {
          dec.add(first + j)
          j += 1
        }
        prev = first + run - 1
      }
      this._pg_rowOf = rowOf
      this._pg_leads = leads
      this._pg_dec = dec
      this._pg_decReady = true
    }
  }
  fn _pg_loadEncode() {
    if !this._pg_encReady {
      this._pg_loadDecode()
      let dec = this._pg_dec
      let rowOf = this._pg_rowOf
      let leads = this._pg_leads
      var enc: List<i32> = []
      var c = 0
      while c < 65536 {
        enc.add(-1)
        c += 1
      }
      var b = 0
      while b < 256 {
        if rowOf[b] < 0 {
          let u = dec[b]
          if enc[u] < 0 {
            enc[u] = b
          }
        }
        b += 1
      }
      var r = 0
      while r < leads.count {
        let rowStart = 256 + 256 * r
        let lead = leads[r] << 8
        var t = 0
        while t < 256 {
          let u = dec[rowStart + t]
          if enc[u] < 0 {
            enc[u] = lead | t
          }
          t += 1
        }
        r += 1
      }
      var cp = -1
      let exceptions = this._pg_varint()
      var k = 0
      while k < exceptions {
        cp = cp + 1 + this._pg_varint()
        enc[cp] = this._pg_entry()
        k += 1
      }
      cp = -1
      let extras = this._pg_varint()
      k = 0
      while k < extras {
        cp = cp + 1 + this._pg_varint()
        enc[cp] = this._pg_entry() | 65536
        k += 1
      }
      this._pg_enc = enc
      this._pg_raw = []
      this._pg_encReady = true
    }
  }
}

class Encoding {
  let codePage: i32
  let _pg_kind: i32
  let _pg_bestFit: bool
  let _pg_table: _pg_CodeTable
  constructor(codePage: i32, kind: i32, bestFit: bool, table: _pg_CodeTable) {
    this.codePage = codePage
    this._pg_kind = kind
    this._pg_bestFit = bestFit
    this._pg_table = table
  }
  static fn utf8(): Encoding => Encoding(65001, 0, false, _pg_CodeTable(""))
  static fn utf16le(): Encoding => Encoding(1200, 1, false, _pg_CodeTable(""))
  static fn ascii(): Encoding => Encoding(20127, 2, false, _pg_CodeTable(""))
  static fn _pg_fromTable(codePage: i32, blob: string): Encoding => Encoding(codePage, 3, true, _pg_CodeTable(blob))
  fn withReplacementFallback(): Encoding => Encoding(this.codePage, this._pg_kind, false, this._pg_table)

  fn decode(data: Bytes): string => this._pg_decode(data, 0, data.length)
  fn decodeRange(data: Bytes, offset: i32, count: i32): string {
    let n = data.length
    if offset < 0 || count < 0 || offset > n - count {
      throw Error("decodeRange: ${count} byte(s) from offset ${offset} is out of range for length ${n}")
    }
    return this._pg_decode(data, offset, count)
  }
  fn _pg_decode(data: Bytes, offset: i32, count: i32): string {
    let stop = offset + count
    var cps: List<i32> = []
    if this._pg_kind == 0 {
      Encoding._pg_decodeUtf8(data, offset, stop, cps)
    } else if this._pg_kind == 1 {
      Encoding._pg_decodeUtf16(data, offset, stop, cps)
    } else if this._pg_kind == 2 {
      var i = offset
      while i < stop {
        let b = (i32)data[i]
        if b < 128 {
          cps.add(b)
        } else {
          cps.add(63)
        }
        i += 1
      }
    } else {
      let t = this._pg_table
      t._pg_loadDecode()
      let dec = t._pg_dec
      let rowOf = t._pg_rowOf
      var i = offset
      while i < stop {
        let b = (i32)data[i]
        let row = rowOf[b]
        let nx = i + 1
        if row >= 0 && nx < stop {
          cps.add(dec[256 + 256 * row + (i32)data[nx]])
          i += 2
        } else {
          cps.add(dec[b])
          i += 1
        }
      }
    }
    return __pgCodec.fromCodePoints(cps)
  }
  static fn _pg_decodeUtf8(data: Bytes, start: i32, stop: i32, cps: List<i32>) {
    var i = start
    while i < stop {
      let b0 = (i32)data[i]
      if b0 < 128 {
        cps.add(b0)
        i += 1
      } else {
        var need = 0
        var lo = 128
        var hi = 191
        var cp = 0
        if b0 >= 0xC2 && b0 <= 0xDF {
          need = 1
          cp = b0 & 0x1F
        } else if b0 >= 0xE0 && b0 <= 0xEF {
          need = 2
          cp = b0 & 0x0F
          if b0 == 0xE0 {
            lo = 0xA0
          }
          if b0 == 0xED {
            hi = 0x9F
          }
        } else if b0 >= 0xF0 && b0 <= 0xF4 {
          need = 3
          cp = b0 & 0x07
          if b0 == 0xF0 {
            lo = 0x90
          }
          if b0 == 0xF4 {
            hi = 0x8F
          }
        }
        if need == 0 {
          cps.add(0xFFFD)
          i += 1
        } else {
          var j = i + 1
          var k = 0
          var ok = true
          while k < need && ok {
            if j >= stop {
              ok = false
            } else {
              let b = (i32)data[j]
              if b < lo || b > hi {
                ok = false
              } else {
                cp = (cp << 6) | (b & 0x3F)
                lo = 128
                hi = 191
                j += 1
                k += 1
              }
            }
          }
          if ok {
            cps.add(cp)
          } else {
            cps.add(0xFFFD)
          }
          i = j
        }
      }
    }
  }
  static fn _pg_decodeUtf16(data: Bytes, start: i32, stop: i32, cps: List<i32>) {
    var i = start
    while i + 1 < stop {
      let u = (i32)data[i] | ((i32)data[i + 1] << 8)
      i += 2
      if u >= 0xD800 && u <= 0xDBFF {
        var v = -1
        if i + 1 < stop {
          v = (i32)data[i] | ((i32)data[i + 1] << 8)
        }
        if v >= 0xDC00 && v <= 0xDFFF {
          cps.add(0x10000 + ((u - 0xD800) << 10) + (v - 0xDC00))
          i += 2
        } else {
          cps.add(0xFFFD)
        }
      } else if u >= 0xDC00 && u <= 0xDFFF {
        cps.add(0xFFFD)
      } else {
        cps.add(u)
      }
    }
    if i < stop {
      cps.add(0xFFFD)
    }
  }

  fn encode(s: string): Bytes {
    let units = __pgCodec.units(s)
    var dst: List<u8> = []
    if this._pg_kind == 0 {
      Encoding._pg_encodeUtf8(units, dst)
    } else if this._pg_kind == 1 {
      Encoding._pg_encodeUtf16(units, dst)
    } else if this._pg_kind == 2 {
      for u in units {
        if u < 128 {
          dst.add((u8)u)
        } else {
          dst.add(63u8)
        }
      }
    } else {
      this._pg_encodeTable(units, dst)
    }
    return Bytes.fromList(dst)
  }
  fn _pg_encodeTable(units: List<i32>, dst: List<u8>) {
    let t = this._pg_table
    t._pg_loadEncode()
    let enc = t._pg_enc
    let bestFit = this._pg_bestFit
    var flag = 2
    if bestFit {
      flag = 1
    }
    let onePerPair = (t._pg_flags & flag) != 0
    let n = units.count
    var i = 0
    while i < n {
      let u = units[i]
      i += 1
      if u >= 0xD800 && u <= 0xDFFF {
        dst.add(63u8)
        if u <= 0xDBFF && i < n && units[i] >= 0xDC00 && units[i] <= 0xDFFF {
          i += 1
          if !onePerPair {
            dst.add(63u8)
          }
        }
      } else {
        let v = enc[u]
        if v < 0 || (v >= 65536 && !bestFit) {
          dst.add(63u8)
        } else {
          if (v & 65535) > 255 {
            dst.add((u8)((v >> 8) & 255))
          }
          dst.add((u8)(v & 255))
        }
      }
    }
  }
  static fn _pg_encodeUtf8(units: List<i32>, dst: List<u8>) {
    let n = units.count
    var i = 0
    while i < n {
      var c = units[i]
      i += 1
      if c >= 0xD800 && c <= 0xDFFF {
        if c <= 0xDBFF && i < n && units[i] >= 0xDC00 && units[i] <= 0xDFFF {
          c = 0x10000 + ((c - 0xD800) << 10) + (units[i] - 0xDC00)
          i += 1
        } else {
          c = 0xFFFD
        }
      }
      if c < 0x80 {
        dst.add((u8)c)
      } else if c < 0x800 {
        dst.add((u8)(0xC0 | (c >> 6)))
        dst.add((u8)(0x80 | (c & 63)))
      } else if c < 0x10000 {
        dst.add((u8)(0xE0 | (c >> 12)))
        dst.add((u8)(0x80 | ((c >> 6) & 63)))
        dst.add((u8)(0x80 | (c & 63)))
      } else {
        dst.add((u8)(0xF0 | (c >> 18)))
        dst.add((u8)(0x80 | ((c >> 12) & 63)))
        dst.add((u8)(0x80 | ((c >> 6) & 63)))
        dst.add((u8)(0x80 | (c & 63)))
      }
    }
  }
  static fn _pg_encodeUtf16(units: List<i32>, dst: List<u8>) {
    let n = units.count
    var i = 0
    while i < n {
      var u = units[i]
      i += 1
      if u >= 0xD800 && u <= 0xDFFF {
        if u <= 0xDBFF && i < n && units[i] >= 0xDC00 && units[i] <= 0xDFFF {
          dst.add((u8)(u & 255))
          dst.add((u8)(u >> 8))
          u = units[i]
          i += 1
        } else {
          u = 0xFFFD
        }
      }
      dst.add((u8)(u & 255))
      dst.add((u8)(u >> 8))
    }
  }

  // An exact encoding exists (a best-fit substitution does not count). A lone surrogate is false everywhere, an
  // astral code point is false on every code page and true on UTF-8/UTF-16LE.
  fn canEncode(codePoint: i32): bool {
    if codePoint < 0 || codePoint > 0x10FFFF || (codePoint >= 0xD800 && codePoint <= 0xDFFF) {
      return false
    }
    if this._pg_kind <= 1 {
      return true
    }
    if this._pg_kind == 2 {
      return codePoint < 128
    }
    if codePoint > 0xFFFF {
      return false
    }
    let t = this._pg_table
    t._pg_loadEncode()
    let v = t._pg_enc[codePoint]
    return v >= 0 && v < 65536
  }

  // The number of BOM bytes `data` starts with for this encoding (EF BB BF for UTF-8, FF FE for UTF-16LE), or 0.
  fn skipBom(data: Bytes): i32 {
    let n = data.length
    if this._pg_kind == 0 && n >= 3 && (i32)data[0] == 0xEF && (i32)data[1] == 0xBB && (i32)data[2] == 0xBF {
      return 3
    }
    if this._pg_kind == 1 && n >= 2 && (i32)data[0] == 0xFF && (i32)data[1] == 0xFE {
      return 2
    }
    return 0
  }
}
)PG";

// std.meta (P42 R3, D8/D9) — the shapes `Meta.members<T, A, V>()` and `Meta.memberGroups<T, A, V, C>()` desugar
// into: one `MetaMember` per member of T carrying A (its name, its A value, a getter wrapping the member in V's
// case, and a setter, null for a read-only member), and one `MetaGroup` per class level, root base first. Plain
// .pg, so each target emits it like any user class. The desugaring links it without a user import
// (linkImplicitStd); a module naming the types imports them as usual. D21 emits it once, as its own file.
const char* STD_META = R"PG(
import { List } from "std.collections"

class MetaMember<T, A, V> {
  let name: string
  let attr: A
  let get: (T) => V
  let set: ((T, V) => unit)?
  constructor(name: string, attr: A, get: (T) => V, set: ((T, V) => unit)?) {
    this.name = name
    this.attr = attr
    this.get = get
    this.set = set
  }
}

class MetaGroup<T, A, V, C> {
  let typeName: string
  let classAttr: C?
  let members: List<MetaMember<T, A, V>>
  constructor(typeName: string, classAttr: C?, members: List<MetaMember<T, A, V>>) {
    this.typeName = typeName
    this.classAttr = classAttr
    this.members = members
  }
}
)PG";

// The core prelude — `extern class`es always linked into every compilation (no import: `throw`/typed
// `catch`/`Error`/`yield`/`Iterable` are core language surface, not std). They declare their per-target
// type spelling (and, for Error, construction + the `message` property) via the binding mechanism, so the
// emitters carry no hardcoded Error/Iterable mapping — they're data here, dogfooding the P10 plugin path.
// The scalar `parse` classes (P19 slice 1, the P13 "std, not compiler" move): sema still types
// `i32.parse(s)` intrinsically, but the EMISSION comes from std.core itself — since the P40 review (B3)
// `parse`/`tryParse` are .pg guards (one strict grammar, one Error message) over an unchecked per-target
// `__pgParse` binding arm, so the natives' disagreements on `12a`, `1e3`, `0x1F`, `""` or an out-of-range
// value never reach the program. Scalar names are plain identifiers, so `extern class i32` parses; the
// classes declare no `type` block, so the scalar spelling tables stay authoritative.
const char* STD_CORE = R"PG(
extern class Error {
  type {
  }
  constructor(message: string) {
  }
  let message: string {
  }
}
extern class Iterable<T> {
  type {
  }
}
// The fixed-size array `T[]` (surface sugar parses to `Array<T>`). Always linked, like `Iterable` — `[]` is
// core syntax, not a std import. It deliberately declares NO add/remove/clear: an array is fixed-size (maps
// to a C# `T[]`), so mutating its size is a type error. Element get/set (`a[i]`), `count`, and `for x in a`
// are compiler-handled (same as List); construction and the element-type spelling come from the bindings.
extern class Array<T> {
  type {
  }
  constructor() {
  }
  let count: i32 {
  }
}
// A marker constraint for numeric type parameters, like .NET's System.Numerics.INumber<T>: the numeric
// scalars (i8..u64, f32, f64) satisfy it. Used only as a generic bound (`<T: INumber>`) so a non-numeric
// type argument to a numeric-generic (Math.min/max/abs/round, or user code) is rejected at Polyglot compile
// time — better DX than the target compiler catching it (C#) or, worse, a silent NaN (TS). It is
// compile-time-only: the bound is ERASED from the emitted C#/TS (see csWhere / tsGenerics), since the target
// languages already type-check numeric operations and have no matching constraint spelling.
extern class INumber { }
union Option<T> {
  Some(value: T)
  None
}
// The scalar text grammar (P40 review B3), written ONCE here over two raw primitives, so the four targets
// cannot drift: an integer is `[+-]?[0-9]+` within the type's range, a float is
// `[+-]?(digits[.digits*] | .digits)([eE][+-]?digits)?` (overflow reads as an infinity, on every target).
// No whitespace, no `_`, no hex/octal prefix, no `NaN`/`Infinity`, no empty string. The primitives index the
// target's OWN string units (UTF-16 / code points / UTF-8 bytes): the grammar is pure ASCII, so any non-ASCII
// unit fails it whichever unit a target counts in.
extern class __pgText {
  static fn rawLen(s: string): i32 {
  }
  static fn rawCode(s: string, index: i32): i32 {
  }
  // The range test compares DIGIT STRINGS (sign stripped, leading zeros dropped) against the bound's
  // magnitude — no wider number type needed, so i64/u64 bounds work on every target (PHP has no 64-bit headroom).
  static fn isInt(s: string, minMagnitude: string, maxMagnitude: string): bool {
    let n = __pgText.rawLen(s)
    var i = 0
    var neg = false
    if n > 0 {
      let c0 = __pgText.rawCode(s, 0)
      if c0 == 45 {
        neg = true
        i = 1
      } else if c0 == 43 {
        i = 1
      }
    }
    if i >= n {
      return false
    }
    var k = i
    while k < n {
      let c = __pgText.rawCode(s, k)
      if c < 48 || c > 57 {
        return false
      }
      k += 1
    }
    while i < n - 1 && __pgText.rawCode(s, i) == 48 {
      i += 1
    }
    var bound = maxMagnitude
    if neg {
      bound = minMagnitude
    }
    let digits = n - i
    let width = __pgText.rawLen(bound)
    if digits != width {
      return digits < width
    }
    var j = 0
    while j < digits {
      let a = __pgText.rawCode(s, i + j)
      let b = __pgText.rawCode(bound, j)
      if a != b {
        return a < b
      }
      j += 1
    }
    return true
  }
  static fn isFloat(s: string): bool {
    let n = __pgText.rawLen(s)
    var i = 0
    if i < n && (__pgText.rawCode(s, i) == 43 || __pgText.rawCode(s, i) == 45) {
      i += 1
    }
    var digits = 0
    while i < n && __pgText.rawCode(s, i) >= 48 && __pgText.rawCode(s, i) <= 57 {
      i += 1
      digits += 1
    }
    if i < n && __pgText.rawCode(s, i) == 46 {
      i += 1
      while i < n && __pgText.rawCode(s, i) >= 48 && __pgText.rawCode(s, i) <= 57 {
        i += 1
        digits += 1
      }
    }
    if digits == 0 {
      return false
    }
    if i < n && (__pgText.rawCode(s, i) == 101 || __pgText.rawCode(s, i) == 69) {
      i += 1
      if i < n && (__pgText.rawCode(s, i) == 43 || __pgText.rawCode(s, i) == 45) {
        i += 1
      }
      var expDigits = 0
      while i < n && __pgText.rawCode(s, i) >= 48 && __pgText.rawCode(s, i) <= 57 {
        i += 1
        expDigits += 1
      }
      if expDigits == 0 {
        return false
      }
    }
    return i == n
  }
  // Hex text (P42 D5): uppercase, two's complement at the type's width, no leading zeros beyond `minWidth`
  // (.NET's ToString("X")/("X<n>")). Parsing is .NET's NumberStyles.HexNumber without its whitespace:
  // `[0-9A-Fa-f]+`, leading zeros free, at most width/4 significant digits, the bits read at the width.
  static fn hexValue(c: i32): i32 {
    if c >= 48 && c <= 57 {
      return c - 48
    }
    if c >= 65 && c <= 70 {
      return c - 55
    }
    if c >= 97 && c <= 102 {
      return c - 87
    }
    return -1
  }
  static fn hexDigit(d: i32): string {
    if d < 10 {
      return "${d}"
    } else if d == 10 {
      return "A"
    } else if d == 11 {
      return "B"
    } else if d == 12 {
      return "C"
    } else if d == 13 {
      return "D"
    } else if d == 14 {
      return "E"
    }
    return "F"
  }
  static fn padHex(s: string, minWidth: i32): string {
    var r = s
    var n = __pgText.rawLen(s)
    if n == 0 {
      r = "0"
      n = 1
    }
    while n < minWidth {
      r = "0" + r
      n += 1
    }
    return r
  }
  static fn hex32(v: u32, minWidth: i32): string {
    var s = ""
    var x = v
    while x != 0u32 {
      s = __pgText.hexDigit((i32)(x & 15u32)) + s
      x = x >> 4
    }
    return __pgText.padHex(s, minWidth)
  }
  // A counted loop, not `while x != 0`: PHP holds a u64 at or above 2^63 as a negative int and shifts it
  // arithmetically (SPEC §9 PHP caveat), so it never reaches zero. Nibble k reads bits 4k..4k+3 either way.
  static fn hex64(v: u64, minWidth: i32): string {
    var top = 1
    var k = 0
    while k < 16 {
      if ((v >> (4 * k)) & 15u64) != 0u64 {
        top = k + 1
      }
      k += 1
    }
    var width = top
    if minWidth > width {
      width = minWidth
    }
    var s = ""
    var i = width - 1
    while i >= 0 {
      if i >= 16 {
        s = s + "0"
      } else {
        s = s + __pgText.hexDigit((i32)((v >> (4 * i)) & 15u64))
      }
      i -= 1
    }
    return s
  }
  static fn isHex(s: string, maxDigits: i32): bool {
    let n = __pgText.rawLen(s)
    if n == 0 {
      return false
    }
    var i = 0
    while i < n {
      if __pgText.hexValue(__pgText.rawCode(s, i)) < 0 {
        return false
      }
      i += 1
    }
    var k = 0
    while k < n - 1 && __pgText.rawCode(s, k) == 48 {
      k += 1
    }
    return n - k <= maxDigits
  }
  static fn hexBits32(s: string): u32 {
    let n = __pgText.rawLen(s)
    var v = 0u32
    var i = 0
    while i < n {
      v = (v << 4) | (u32)__pgText.hexValue(__pgText.rawCode(s, i))
      i += 1
    }
    return v
  }
  static fn hexBits64(s: string): u64 {
    let n = __pgText.rawLen(s)
    var v = 0u64
    var i = 0
    while i < n {
      v = (v << 4) | (u64)(u32)__pgText.hexValue(__pgText.rawCode(s, i))
      i += 1
    }
    return v
  }
}
extern class i8 {
  static fn __pgParse(s: string): i8 {
  }
  static fn parse(s: string): i8 {
    if !__pgText.isInt(s, "128", "127") {
      throw Error("i8.parse: '${s}' is not a valid i8")
    }
    return i8.__pgParse(s)
  }
  static fn tryParse(s: string): i8? {
    if !__pgText.isInt(s, "128", "127") {
      return null
    }
    return i8.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex32((u32)(u8)this, minWidth)
  }
  static fn parseHex(s: string): i8 {
    if !__pgText.isHex(s, 2) {
      throw Error("i8.parseHex: '${s}' is not a valid i8 hex number")
    }
    return (i8)(u8)__pgText.hexBits32(s)
  }
  static fn tryParseHex(s: string): i8? {
    if !__pgText.isHex(s, 2) {
      return null
    }
    return (i8)(u8)__pgText.hexBits32(s)
  }
}
extern class i16 {
  static fn __pgParse(s: string): i16 {
  }
  static fn parse(s: string): i16 {
    if !__pgText.isInt(s, "32768", "32767") {
      throw Error("i16.parse: '${s}' is not a valid i16")
    }
    return i16.__pgParse(s)
  }
  static fn tryParse(s: string): i16? {
    if !__pgText.isInt(s, "32768", "32767") {
      return null
    }
    return i16.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex32((u32)(u16)this, minWidth)
  }
  static fn parseHex(s: string): i16 {
    if !__pgText.isHex(s, 4) {
      throw Error("i16.parseHex: '${s}' is not a valid i16 hex number")
    }
    return (i16)(u16)__pgText.hexBits32(s)
  }
  static fn tryParseHex(s: string): i16? {
    if !__pgText.isHex(s, 4) {
      return null
    }
    return (i16)(u16)__pgText.hexBits32(s)
  }
}
extern class i32 {
  static fn __pgParse(s: string): i32 {
  }
  static fn parse(s: string): i32 {
    if !__pgText.isInt(s, "2147483648", "2147483647") {
      throw Error("i32.parse: '${s}' is not a valid i32")
    }
    return i32.__pgParse(s)
  }
  static fn tryParse(s: string): i32? {
    if !__pgText.isInt(s, "2147483648", "2147483647") {
      return null
    }
    return i32.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex32((u32)this, minWidth)
  }
  static fn parseHex(s: string): i32 {
    if !__pgText.isHex(s, 8) {
      throw Error("i32.parseHex: '${s}' is not a valid i32 hex number")
    }
    return (i32)__pgText.hexBits32(s)
  }
  static fn tryParseHex(s: string): i32? {
    if !__pgText.isHex(s, 8) {
      return null
    }
    return (i32)__pgText.hexBits32(s)
  }
}
extern class i64 {
  static fn __pgParse(s: string): i64 {
  }
  static fn parse(s: string): i64 {
    if !__pgText.isInt(s, "9223372036854775808", "9223372036854775807") {
      throw Error("i64.parse: '${s}' is not a valid i64")
    }
    return i64.__pgParse(s)
  }
  static fn tryParse(s: string): i64? {
    if !__pgText.isInt(s, "9223372036854775808", "9223372036854775807") {
      return null
    }
    return i64.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex64((u64)this, minWidth)
  }
  static fn parseHex(s: string): i64 {
    if !__pgText.isHex(s, 16) {
      throw Error("i64.parseHex: '${s}' is not a valid i64 hex number")
    }
    return (i64)__pgText.hexBits64(s)
  }
  static fn tryParseHex(s: string): i64? {
    if !__pgText.isHex(s, 16) {
      return null
    }
    return (i64)__pgText.hexBits64(s)
  }
}
extern class i53 {
  static fn __pgParse(s: string): i53 {
  }
  static fn parse(s: string): i53 {
    if !__pgText.isInt(s, "9007199254740991", "9007199254740991") {
      throw Error("i53.parse: '${s}' is not a valid i53")
    }
    return i53.__pgParse(s)
  }
  static fn tryParse(s: string): i53? {
    if !__pgText.isInt(s, "9007199254740991", "9007199254740991") {
      return null
    }
    return i53.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex64((u64)(i64)this, minWidth)
  }
  static fn parseHex(s: string): i53 {
    if !__pgText.isHex(s, 16) {
      throw Error("i53.parseHex: '${s}' is not a valid i53 hex number")
    }
    let v = (i64)__pgText.hexBits64(s)
    if v > 9007199254740991i64 || v < -9007199254740991i64 {
      throw Error("i53.parseHex: '${s}' is not a valid i53 hex number")
    }
    return (i53)v
  }
  static fn tryParseHex(s: string): i53? {
    if !__pgText.isHex(s, 16) {
      return null
    }
    let v = (i64)__pgText.hexBits64(s)
    if v > 9007199254740991i64 || v < -9007199254740991i64 {
      return null
    }
    return (i53)v
  }
}
// P45 D13: checked like i53, ±(2^127−1). Its text is decimal only.
extern class i128 {
  static fn __pgParse(s: string): i128 {
  }
  static fn parse(s: string): i128 {
    if !__pgText.isInt(s, "170141183460469231731687303715884105727", "170141183460469231731687303715884105727") {
      throw Error("i128.parse: '${s}' is not a valid i128")
    }
    return i128.__pgParse(s)
  }
  static fn tryParse(s: string): i128? {
    if !__pgText.isInt(s, "170141183460469231731687303715884105727", "170141183460469231731687303715884105727") {
      return null
    }
    return i128.__pgParse(s)
  }
}
extern class u8 {
  static fn __pgParse(s: string): u8 {
  }
  static fn parse(s: string): u8 {
    if !__pgText.isInt(s, "0", "255") {
      throw Error("u8.parse: '${s}' is not a valid u8")
    }
    return u8.__pgParse(s)
  }
  static fn tryParse(s: string): u8? {
    if !__pgText.isInt(s, "0", "255") {
      return null
    }
    return u8.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex32((u32)this, minWidth)
  }
  static fn parseHex(s: string): u8 {
    if !__pgText.isHex(s, 2) {
      throw Error("u8.parseHex: '${s}' is not a valid u8 hex number")
    }
    return (u8)__pgText.hexBits32(s)
  }
  static fn tryParseHex(s: string): u8? {
    if !__pgText.isHex(s, 2) {
      return null
    }
    return (u8)__pgText.hexBits32(s)
  }
}
extern class u16 {
  static fn __pgParse(s: string): u16 {
  }
  static fn parse(s: string): u16 {
    if !__pgText.isInt(s, "0", "65535") {
      throw Error("u16.parse: '${s}' is not a valid u16")
    }
    return u16.__pgParse(s)
  }
  static fn tryParse(s: string): u16? {
    if !__pgText.isInt(s, "0", "65535") {
      return null
    }
    return u16.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex32((u32)this, minWidth)
  }
  static fn parseHex(s: string): u16 {
    if !__pgText.isHex(s, 4) {
      throw Error("u16.parseHex: '${s}' is not a valid u16 hex number")
    }
    return (u16)__pgText.hexBits32(s)
  }
  static fn tryParseHex(s: string): u16? {
    if !__pgText.isHex(s, 4) {
      return null
    }
    return (u16)__pgText.hexBits32(s)
  }
}
extern class u32 {
  static fn __pgParse(s: string): u32 {
  }
  static fn parse(s: string): u32 {
    if !__pgText.isInt(s, "0", "4294967295") {
      throw Error("u32.parse: '${s}' is not a valid u32")
    }
    return u32.__pgParse(s)
  }
  static fn tryParse(s: string): u32? {
    if !__pgText.isInt(s, "0", "4294967295") {
      return null
    }
    return u32.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex32(this, minWidth)
  }
  static fn parseHex(s: string): u32 {
    if !__pgText.isHex(s, 8) {
      throw Error("u32.parseHex: '${s}' is not a valid u32 hex number")
    }
    return __pgText.hexBits32(s)
  }
  static fn tryParseHex(s: string): u32? {
    if !__pgText.isHex(s, 8) {
      return null
    }
    return __pgText.hexBits32(s)
  }
}
extern class u64 {
  static fn __pgParse(s: string): u64 {
  }
  static fn parse(s: string): u64 {
    if !__pgText.isInt(s, "0", "18446744073709551615") {
      throw Error("u64.parse: '${s}' is not a valid u64")
    }
    return u64.__pgParse(s)
  }
  static fn tryParse(s: string): u64? {
    if !__pgText.isInt(s, "0", "18446744073709551615") {
      return null
    }
    return u64.__pgParse(s)
  }
  fn toHex(minWidth: i32 = 0): string {
    return __pgText.hex64(this, minWidth)
  }
  static fn parseHex(s: string): u64 {
    if !__pgText.isHex(s, 16) {
      throw Error("u64.parseHex: '${s}' is not a valid u64 hex number")
    }
    return __pgText.hexBits64(s)
  }
  static fn tryParseHex(s: string): u64? {
    if !__pgText.isHex(s, 16) {
      return null
    }
    return __pgText.hexBits64(s)
  }
}
extern class f32 {
  static fn __pgParse(s: string): f32 {
  }
  // Bit casts (P42 D4): exact for ±0, ±∞ and subnormals; a NaN's payload and sign are unspecified (SPEC §9).
  static fn toBits(x: f32): i32 {
  }
  static fn fromBits(b: i32): f32 {
  }
  static fn parse(s: string): f32 {
    if !__pgText.isFloat(s) {
      throw Error("f32.parse: '${s}' is not a valid f32")
    }
    return f32.__pgParse(s)
  }
  static fn tryParse(s: string): f32? {
    if !__pgText.isFloat(s) {
      return null
    }
    return f32.__pgParse(s)
  }
}
extern class f64 {
  static fn __pgParse(s: string): f64 {
  }
  static fn toBits(x: f64): i64 {
  }
  static fn fromBits(b: i64): f64 {
  }
  static fn parse(s: string): f64 {
    if !__pgText.isFloat(s) {
      throw Error("f64.parse: '${s}' is not a valid f64")
    }
    return f64.__pgParse(s)
  }
  static fn tryParse(s: string): f64? {
    if !__pgText.isFloat(s) {
      return null
    }
    return f64.__pgParse(s)
  }
}
)PG";

// std.sequences (P42 R6, D13): eager sequence operations on `List<T>` and `T[]`, written once in .pg so the order
// and number of lambda calls are identical on every target (a native LINQ / Array.prototype binding would bring
// four semantics: an unstable C# List.Sort, a checked LINQ Sum, lazy Select, FirstOrDefault's 0). Every result is
// a new `List`. Each operation is written once below, over the receiver `@R@`; the module holds it for `List<T>`
// and for `T[]` (S2: an `Iterable<T>` extension binds neither, the extern classes being unrelated).
const char* STD_SEQUENCES_GENERIC = R"PG(
extension fn @R@.map<U>(f: (T) => U): List<U> {
  let out = List<U>()
  for x in this {
    out.add(f(x))
  }
  return out
}
// `f` returns null for an element to drop: `items.mapNotNull((x) => x as Line)` tests and casts in one pass.
extension fn @R@.mapNotNull<U>(f: (T) => U?): List<U> {
  let out = List<U>()
  for x in this {
    let y = f(x)
    if y != null {
      out.add(y)
    }
  }
  return out
}
extension fn @R@.filter(pred: (T) => bool): List<T> {
  let out = List<T>()
  for x in this {
    if pred(x) {
      out.add(x)
    }
  }
  return out
}
// Stops at the first element `pred` accepts.
extension fn @R@.any(pred: (T) => bool): bool {
  for x in this {
    if pred(x) {
      return true
    }
  }
  return false
}
// Stops at the first element `pred` rejects.
extension fn @R@.all(pred: (T) => bool): bool {
  for x in this {
    if !pred(x) {
      return false
    }
  }
  return true
}
// The first element `pred` accepts, testing from the start; null when none does.
extension fn @R@.firstOrNull(pred: (T) => bool): T? {
  for x in this {
    if pred(x) {
      return x
    }
  }
  return null
}
// The last element `pred` accepts, testing from the end (so it stops at the first match from there).
extension fn @R@.lastOrNull(pred: (T) => bool): T? {
  var i = this.count - 1
  while i >= 0 {
    let x = this[i]
    if pred(x) {
      return x
    }
    i -= 1
  }
  return null
}
// Named apart from the `count` property (E7: `xs.count(pred)` would be a call of the property).
extension fn @R@.indexWhere(pred: (T) => bool): i32 {
  for i in 0..this.count {
    if pred(this[i]) {
      return i
    }
  }
  return -1
}
extension fn @R@.countWhere(pred: (T) => bool): i32 {
  var n = 0
  for x in this {
    if pred(x) {
      n += 1
    }
  }
  return n
}
extension fn @R@.fold<A>(initial: A, f: (A, T) => A): A {
  var acc = initial
  for x in this {
    acc = f(acc, x)
  }
  return acc
}
// A stable top-down merge sort into a new list: `cmp(a, b)` returns a negative, zero or positive i32, and on a tie
// the earlier element goes first. One algorithm on every target, so even an inconsistent comparer sees the same
// calls in the same order and gives the same output.
extension fn @R@.sortWith(cmp: (T, T) => i32): List<T> => this.__pgSortRange(0, this.count, cmp)
extension fn @R@.__pgSortRange(lo: i32, hi: i32, cmp: (T, T) => i32): List<T> {
  if hi - lo <= 1 {
    let one = List<T>()
    if hi - lo == 1 {
      one.add(this[lo])
    }
    return one
  }
  let mid = lo + (hi - lo) / 2
  let a = this.__pgSortRange(lo, mid, cmp)
  let b = this.__pgSortRange(mid, hi, cmp)
  let out = List<T>()
  var i = 0
  var j = 0
  while i < a.count && j < b.count {
    if cmp(a[i], b[j]) <= 0 {
      out.add(a[i])
      i += 1
    } else {
      out.add(b[j])
      j += 1
    }
  }
  while i < a.count {
    out.add(a[i])
    i += 1
  }
  while j < b.count {
    out.add(b[j])
    j += 1
  }
  return out
}
extension fn @R@.toList(): List<T> {
  let out = List<T>()
  for x in this {
    out.add(x)
  }
  return out
}
// A copy as a fixed-size array (a per-target binding: the language has no sized array construction).
extension fn @R@.toArray(): T[] {
}
)PG";

// The per-element-type operations, as extension specializations (P42 slice 6: an extension on `List<i32>` beside
// one on `List<T>`, keyed by the receiver's spelling, ast.hpp). They cannot be one generic body: C# has no `+` or
// `<` on a type parameter (INumber is erased), and a generic body cannot choose each type's §3.C wrap on TS,
// Python and PHP (sema refuses arithmetic on a type parameter). `@R@` is the receiver, `@E@` the element type and
// `@ZERO@` a zero literal of it (`0u8`, `0.0f`: an unsuffixed `0` is an i32, which does not narrow implicitly).
// Each body is a plain loop, so no target's built-in decides an edge (PR #84 review):
// - `sum` adds left to right and wraps like the element type's own `+` (§3.C). LINQ's Sum is checked, and Python
//   3.12's sum() compensates float error (Neumaier).
// - `min`/`max` on an empty sequence throw one Error text, and `minOrNull`/`maxOrNull` return null.
// - On f32/f64 the first NaN met is the result (NaN propagates, as JS Math.min does; LINQ, Python and PHP each
//   follow another rule). `@NAN@` is that test, empty for the integer types.
const char* STD_SEQUENCES_NUMERIC = R"PG(
extension fn @R@.sum(): @E@ {
  var s = @ZERO@
  for x in this {
    s += x
  }
  return s
}
extension fn @R@.min(): @E@ {
  if this.count == 0 {
    throw Error("min: the sequence is empty")
  }
  var m = this[0]
  for x in this {
@NAN@    if x < m {
      m = x
    }
  }
  return m
}
extension fn @R@.max(): @E@ {
  if this.count == 0 {
    throw Error("max: the sequence is empty")
  }
  var m = this[0]
  for x in this {
@NAN@    if x > m {
      m = x
    }
  }
  return m
}
extension fn @R@.minOrNull(): @E@? {
  if this.count == 0 {
    return null
  }
  var m = this[0]
  for x in this {
@NAN@    if x < m {
      m = x
    }
  }
  return m
}
extension fn @R@.maxOrNull(): @E@? {
  if this.count == 0 {
    return null
  }
  var m = this[0]
  for x in this {
@NAN@    if x > m {
      m = x
    }
  }
  return m
}
)PG";
// The NaN test spliced into the float types' min/max loops.
const char* STD_SEQUENCES_NAN_TEST = "    if Math.isNaN(x) {\n      return x\n    }\n";
// `contains` compares with the element type's own `==`, so it is declared for the scalars, whose `==` agrees on
// every target. (`==` on a type parameter has no form faithful everywhere: C# has none on an unconstrained `T`, and
// TS compares a record by reference where the others compare it structurally.) For another element type,
// `xs.any((y) => y == x)` spells the comparison at a concrete type.
const char* STD_SEQUENCES_CONTAINS = R"PG(
extension fn @R@.contains(item: @E@): bool {
  for x in this {
    if x == item {
      return true
    }
  }
  return false
}
extension fn @R@.indexOf(item: @E@): i32 {
  for i in 0..this.count {
    if this[i] == item {
      return i
    }
  }
  return -1
}
)PG";

// The std.sequences source: each operation above, once per receiver (and per element type for the specializations).
const char* stdSequencesSource() {
    static const std::string src = [] {
        auto fill = [](std::string text, const std::string& recv, const std::string& elem, const std::string& nan) {
            const std::string zero = elem == "f64" ? "0.0" : elem == "f32" ? "0.0f" : "0" + elem;
            for (const auto& [from, to] : {std::pair<std::string, std::string>{"@R@", recv}, {"@E@", elem},
                                           {"@NAN@", nan}, {"@ZERO@", zero}})
                for (std::size_t at = text.find(from); at != std::string::npos; at = text.find(from, at + to.size()))
                    text.replace(at, from.size(), to);
            return text;
        };
        std::string s = "import \"std.collections\"\nimport { Math } from \"std.math\"\n";
        for (const char* recv : {"List<T>", "T[]"}) s += fill(STD_SEQUENCES_GENERIC, recv, "", "");
        const char* numeric[] = {"i8", "i16", "i32", "i53", "i128", "i64", "u8", "u16", "u32", "u64", "f32", "f64"};
        for (const char* e : numeric) {
            const std::string elem = e;
            const std::string nan = elem[0] == 'f' ? STD_SEQUENCES_NAN_TEST : "";
            for (const std::string& recv : {"List<" + elem + ">", elem + "[]"}) {
                s += fill(STD_SEQUENCES_NUMERIC, recv, elem, nan);
                s += fill(STD_SEQUENCES_CONTAINS, recv, elem, "");
            }
        }
        for (const char* e : {"string", "bool", "char"})
            for (const std::string& recv : {"List<" + std::string(e) + ">", std::string(e) + "[]"})
                s += fill(STD_SEQUENCES_CONTAINS, recv, e, "");
        return s;
    }();
    return src.c_str();
}

// std.money — integer minor units with an explicit rounding mode (P45 D8, issue #74 F1). Plain .pg and exact on every
// target: no intermediate leaves the i64 range, so C# and TS never wrap and PHP never falls back to a float. A result
// that does not fit throws. Checked against unbounded integers in docs/prd/issue-112-111-74-batch/spikes/stress.py.
const char* STD_MONEY = R"PG(
import { List } from "std.collections"
import "std.sequences"
import "std.strings"

// (The helpers start with one underscore: Python renames `__name` inside a class body, and Fixed's methods call them.)
enum Rounding { HalfEven, HalfAwayFromZero, TowardZero, AwayFromZero }

fn _pg_magnitude(x: i64, what: string): i64 {
  if x >= 0i64 {
    return x
  }
  let m = 0i64 - x
  if m <= 0i64 || x < -9223372036854775807i64 {
    throw Error("${what}: the smallest i64 is out of range")
  }
  return m
}

// (floor(a * n / d), a * n mod d) for a, n >= 0 and d > 0.
fn _pg_mulDiv(a: i64, n: i64, d: i64, what: string): (i64, i64) {
  let max = 9223372036854775807i64
  if n == 0i64 || a <= max / n {
    let p = a * n
    return (p / d, p % d)
  }
  // Double-and-add over the bits of n, keeping q * d + r equal to a * (the bits of n read so far).
  let qa = a / d
  let ra = a % d
  var q = 0i64
  var r = 0i64
  var bit = 4611686018427387904i64
  while bit > 0i64 {
    var carry = 0i64
    if r >= d - r {
      r = r - (d - r)
      carry = 1i64
    } else {
      r = r + r
    }
    if q > (max - carry) / 2i64 {
      throw Error("${what}: the result is out of range")
    }
    q = q + q + carry
    if (n / bit) % 2i64 == 1i64 {
      carry = 0i64
      if ra > 0i64 && r >= d - ra {
        r = r - (d - ra)
        carry = 1i64
      } else {
        r = r + ra
      }
      if q > max - qa - carry {
        throw Error("${what}: the result is out of range")
      }
      q = q + qa + carry
    }
    bit = bit / 2i64
  }
  return (q, r)
}

fn _pg_roundedQuotient(a: i64, num: i64, den: i64, mode: Rounding, what: string): i64 {
  if den == 0i64 {
    throw Error("${what}: division by zero")
  }
  let d = _pg_magnitude(den, what)
  let (q, r) = _pg_mulDiv(_pg_magnitude(a, what), _pg_magnitude(num, what), d, what)
  var up = false
  if r != 0i64 {
    let rest = d - r
    up = match mode {
      Rounding.TowardZero => false,
      Rounding.AwayFromZero => true,
      Rounding.HalfAwayFromZero => r >= rest,
      Rounding.HalfEven => r > rest || (r == rest && q % 2i64 == 1i64)
    }
  }
  if up && q == 9223372036854775807i64 {
    throw Error("${what}: the result is out of range")
  }
  let m = if up { q + 1i64 } else { q }
  let negative = ((a < 0i64) != (num < 0i64)) != (den < 0i64)
  return if negative { 0i64 - m } else { m }
}

fn divRound(a: i64, b: i64, mode: Rounding): i64 => _pg_roundedQuotient(a, 1i64, b, mode, "divRound")

fn mulDivRound(a: i64, num: i64, den: i64, mode: Rounding): i64 => _pg_roundedQuotient(a, num, den, mode, "mulDivRound")

// Largest remainder: the parts always sum to `total`; equal remainders favour the lower index.
fn allocate(total: i64, weights: List<i64>): List<i64> {
  var sum = 0i64
  for w in weights {
    if w < 0i64 {
      throw Error("allocate: a weight is negative")
    }
    if sum > 9223372036854775807i64 - w {
      throw Error("allocate: the sum of the weights is out of range")
    }
    sum = sum + w
  }
  if sum == 0i64 {
    throw Error("allocate: the weights sum to zero")
  }
  let t = _pg_magnitude(total, "allocate")
  let parts = List<i64>()
  let rests = List<i64>()
  let order = List<i32>()
  var left = t
  for i in 0..weights.count {
    let (q, r) = _pg_mulDiv(t, weights[i], sum, "allocate")
    parts.add(q)
    rests.add(r)
    order.add(i)
    left = left - q
  }
  let ranked = order.sortWith((x, y) => if rests[x] > rests[y] { -1 } else { if rests[x] < rests[y] { 1 } else { 0 } })
  var k = 0
  while left > 0i64 {
    parts[ranked[k]] = parts[ranked[k]] + 1i64
    left = left - 1i64
    k = k + 1
  }
  if total < 0i64 {
    for i in 0..parts.count {
      parts[i] = 0i64 - parts[i]
    }
  }
  return parts
}

fn _pg_checkScale(scale: i32, what: string) {
  if scale < 0 || scale > 18 {
    throw Error("${what}: a scale must be between 0 and 18")
  }
}

fn _pg_power10(n: i32, what: string): i64 {
  if n > 18 {
    throw Error("${what}: the scales are more than 18 digits apart")
  }
  var p = 1i64
  for i in 0..n {
    p = p * 10i64
  }
  return p
}

fn _pg_sameScale(a: i32, b: i32, what: string) {
  if a != b {
    throw Error("${what}: the scales differ (${a} and ${b}); rescale one first")
  }
}

// a + b, checked before it is computed.
fn _pg_checkedSum(a: i64, b: i64, what: string): i64 {
  let max = 9223372036854775807i64
  if (b > 0i64 && a > max - b) || (b < 0i64 && a < 0i64 - max - b) {
    throw Error("${what}: the result is out of range")
  }
  return a + b
}

// An exact decimal: `units` * 10^-scale, so Fixed(1999, 2) is 19.99. The scale is chosen at run time (0, 2 or 3
// decimals per currency). Nothing rounds unless a Rounding is passed, and a result that does not fit is an Error.
// `==` compares units and scale: 1.0 and 1.00 differ until one is rescaled.
// A class, not a record: its constructor refuses a scale that the operations could not work with.
class Fixed {
  let units: i64
  let scale: i32

  constructor(units: i64, scale: i32) {
    _pg_checkScale(scale, "Fixed")
    this.units = units
    this.scale = scale
  }

  operator fn eq(other: Fixed): bool => this.units == other.units && this.scale == other.scale
  operator fn hash(): i32 => (i32)(this.units % 1000003i64) * 31 + this.scale

  // `[+-]digits[.digits]`, with at most `digits` decimals. Anything else is an Error, never a rounding.
  static fn parse(text: string, digits: i32): Fixed {
    _pg_checkScale(digits, "Fixed.parse")
    let n = text.len()
    let negative = n > 0 && text.codePointAt(0) == 45
    var i = if negative || (n > 0 && text.codePointAt(0) == 43) { 1 } else { 0 }
    var total = 0i64
    var whole = 0
    var fraction = 0
    var point = false
    while i < n {
      let c = text.codePointAt(i)
      if c == 46 && !point && whole > 0 {
        point = true
      } else {
        if c < 48 || c > 57 {
          throw Error("Fixed.parse: '${text}' is not a decimal number")
        }
        if total > (9223372036854775807i64 - (i64)(c - 48)) / 10i64 {
          throw Error("Fixed.parse: '${text}' is out of range")
        }
        total = total * 10i64 + (i64)(c - 48)
        if point {
          fraction = fraction + 1
        } else {
          whole = whole + 1
        }
      }
      i = i + 1
    }
    if whole == 0 || (point && fraction == 0) {
      throw Error("Fixed.parse: '${text}' is not a decimal number")
    }
    if fraction > digits {
      throw Error("Fixed.parse: '${text}' has more than ${digits} decimals")
    }
    let sized = _pg_roundedQuotient(total, _pg_power10(digits - fraction, "Fixed.parse"), 1i64, Rounding.TowardZero, "Fixed.parse")
    return Fixed(if negative { 0i64 - sized } else { sized }, digits)
  }

  // The same value with another number of decimals.
  fn rescale(digits: i32, mode: Rounding): Fixed {
    _pg_checkScale(digits, "rescale")
    if digits >= this.scale {
      return Fixed(_pg_roundedQuotient(this.units, _pg_power10(digits - this.scale, "rescale"), 1i64, mode, "rescale"), digits)
    }
    return Fixed(_pg_roundedQuotient(this.units, 1i64, _pg_power10(this.scale - digits, "rescale"), mode, "rescale"), digits)
  }

  fn plus(other: Fixed): Fixed {
    _pg_sameScale(this.scale, other.scale, "plus")
    return Fixed(_pg_checkedSum(this.units, other.units, "plus"), this.scale)
  }

  fn minus(other: Fixed): Fixed {
    _pg_sameScale(this.scale, other.scale, "minus")
    _pg_magnitude(other.units, "minus")
    return Fixed(_pg_checkedSum(this.units, 0i64 - other.units, "minus"), this.scale)
  }

  fn negated(): Fixed {
    _pg_magnitude(this.units, "negated")
    return Fixed(0i64 - this.units, this.scale)
  }

  // this * other with `digits` decimals, rounded once.
  fn times(other: Fixed, digits: i32, mode: Rounding): Fixed {
    _pg_checkScale(digits, "times")
    let drop = this.scale + other.scale - digits
    if drop >= 0 {
      return Fixed(_pg_roundedQuotient(this.units, other.units, _pg_power10(drop, "times"), mode, "times"), digits)
    }
    let exact = _pg_roundedQuotient(this.units, other.units, 1i64, mode, "times")
    return Fixed(_pg_roundedQuotient(exact, _pg_power10(0 - drop, "times"), 1i64, mode, "times"), digits)
  }

  // this / other with `digits` decimals, rounded once.
  fn div(other: Fixed, digits: i32, mode: Rounding): Fixed {
    _pg_checkScale(digits, "div")
    let shift = digits + other.scale - this.scale
    if shift >= 0 {
      return Fixed(_pg_roundedQuotient(this.units, _pg_power10(shift, "div"), other.units, mode, "div"), digits)
    }
    let p = _pg_power10(0 - shift, "div")
    let b = _pg_magnitude(other.units, "div")
    let max = 9223372036854775807i64
    if b <= max / p {
      return Fixed(_pg_roundedQuotient(this.units, 1i64, other.units * p, mode, "div"), digits)
    }
    // The divisor is beyond the i64 range, so the quotient lies between -1 and 1 and only its rounding is left:
    // compare |units| with half of |divisor|. (p is even here: at p = 1 the divisor fits.)
    if this.units == 0i64 {
      return Fixed(0i64, digits)
    }
    let half = p / 2i64
    let a = _pg_magnitude(this.units, "div")
    let fits = b <= max / half
    let above = fits && a > b * half
    let tie = fits && a == b * half
    let up = match mode {
      Rounding.TowardZero => false,
      Rounding.AwayFromZero => true,
      Rounding.HalfAwayFromZero => above || tie,
      Rounding.HalfEven => above
    }
    let sign = if (this.units < 0i64) != (other.units < 0i64) { -1i64 } else { 1i64 }
    return Fixed(if up { sign } else { 0i64 }, digits)
  }

  fn compareTo(other: Fixed): i32 {
    _pg_sameScale(this.scale, other.scale, "compareTo")
    return if this.units < other.units { -1 } else { if this.units > other.units { 1 } else { 0 } }
  }

  // Shares in proportion to the weights, which always sum to this value.
  fn split(weights: List<i64>): List<Fixed> {
    let shares = List<Fixed>()
    for u in allocate(this.units, weights) {
      shares.add(Fixed(u, this.scale))
    }
    return shares
  }

  // `-12.30`: always `scale` decimals, never an exponent, a group separator or a culture.
  fn toText(): string {
    var digits = "${_pg_magnitude(this.units, "toText")}"
    while digits.len() <= this.scale {
      digits = "0" + digits
    }
    let sign = if this.units < 0i64 { "-" } else { "" }
    let cut = digits.len() - this.scale
    let whole = sign + digits.substring(0, cut)
    return if this.scale == 0 { whole } else { whole + "." + digits.substring(cut, digits.len()) }
  }
}
)PG";

// The first-party std module registry: module path -> embedded .pg source. Adding a std module is data,
// not control flow. No filesystem resolver yet (the source is compiled into the binary); user-module
// resolution across files is future work.
struct StdModule { const char* path; const char* source; };
const StdModule STD_MODULES[] = {
    {"std.binary", STD_BINARY},
    {"std.collections", STD_COLLECTIONS},
    {"std.encoding", STD_ENCODING},
    {"std.io", STD_IO},
    {"std.math", STD_MATH},
    {"std.meta", STD_META},
    {"std.money", STD_MONEY},
    {"std.sequences", stdSequencesSource()},
    {"std.strings", STD_STRINGS},
};

// The always-linked core prelude's logical name, so its embedded source is servable (Error/Iterable/…).
const char* kCoreModuleName = "std.core";

// Append all top-level declarations of a loaded module into the root unit (the module's own `imports` were
// already processed by the caller). Everything lands in one unit for sema; module linking (§4.5) later
// partitions emission back out by `originModule`, stamped here: a user module's canonical path, or the
// "<prelude>" sentinel for embedded std/core/lib decls (which are never emitted as their own file).
void mergeDecls(CompilationUnit& mod, CompilationUnit& root, const std::string& origin) {
    for (auto& c : mod.classes)    { c.originModule = origin; root.classes.push_back(std::move(c)); }
    for (auto& r : mod.records)    { r.originModule = origin; root.records.push_back(std::move(r)); }
    for (auto& e : mod.enums)      { e.originModule = origin; root.enums.push_back(std::move(e)); }
    for (auto& u : mod.unions)     { u.originModule = origin; root.unions.push_back(std::move(u)); }
    for (auto& i : mod.interfaces) { i.originModule = origin; root.interfaces.push_back(std::move(i)); }
    for (auto& v : mod.values)     { v.originModule = origin; root.values.push_back(std::move(v)); }
    for (auto& f : mod.functions)  { f.originModule = origin; root.functions.push_back(std::move(f)); }
    for (auto& e : mod.extensions) { e.originModule = origin; root.extensions.push_back(std::move(e)); } // e.g. std.strings
}

// The origin sentinel for embedded std/core/lib decls — never emitted as their own module file (§4.5).
constexpr const char* kPreludeOrigin = ir::kPreludeOrigin;

// The reserved basename of the shared C# prelude file (issue #14): when a multi-file C# project build hoists
// the prelude out, all roots emit this one file (identical content -> the CLI's writeDedup collapses it).
const char* kPreludeBasename = "__polyglot_prelude";

// P42 D21: the reserved basename prefix of a std module's shared file on a per-file-prelude target —
// `__polyglot_std_<module>`, the module's dots as `_` (`std.encoding.cp932` -> `__polyglot_std_encoding_cp932`).
// Host code names these files (a browser build loads a code page with `import()`), so the spelling is a stable
// contract (SPEC §11). A user module may not take a basename with this prefix (isReservedStdBasename).
const char* kStdBasenamePrefix = "__polyglot_std_";

// ASCII case folding for output basenames. Emitted files share a directory, and on a case-insensitive filesystem
// (Windows, the macOS default) `Util` and `util` are one file, so basename uniqueness and the reserved names are
// compared folded. ASCII only and locale-free: a non-ASCII stem is compared exactly.
std::string foldBasename(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}

std::string stdModuleBasename(const std::string& module) {
    std::string tail = module.substr(4); // after "std."
    std::replace(tail.begin(), tail.end(), '.', '_');
    return kStdBasenamePrefix + tail;
}

// P47 D19: a std module's file in the shared std package: `std.text.utf8` -> `text_utf8`.
std::string stdPackageModule(const std::string& module) {
    return stdModuleBasename(module).substr(std::string(kStdBasenamePrefix).size());
}

// The embedded .pg source of a first-party std module, or nullptr: the hand-written registry above, then the
// GENERATED modules (P42 slice 3: the std.encoding pages and their dispatcher, std_encoding_tables.cpp).
const char* stdModuleSource(const std::string& name) {
    for (const auto& m : STD_MODULES)
        if (name == m.path) return m.source;
    for (const GeneratedStdModule* g = kGeneratedStdModules; g->path; ++g)
        if (name == g->path) return g->source;
    return nullptr;
}

// A first-party std module's logical name (the registry above; `std.core` is the prelude, not a module).
bool isStdModuleName(const std::string& name) { return stdModuleSource(name) != nullptr; }

// Module linking (§4.5): what each module imports from other USER modules, so emission can re-emit the
// cross-module reference (a target import statement) instead of the inlined copy. Keyed by the importer's
// canonical id ("" = the entry); std/lib specifiers are excluded (they're the inlined prelude). `fromCanon`
// is the imported module's canonical id (its emitted basename derives from it); `names` is the source's own
// `{ a, b as c }` group.
struct ResolvedImport { std::string fromCanon; std::vector<ImportName> names; bool isNamespace = false; std::string nsAlias; };
using ImportGraph = std::map<std::string, std::vector<ResolvedImport>>;

// The names a module exports: everything it declares at the top level.
std::unordered_set<std::string> exportsOf(const CompilationUnit& mod) {
    std::unordered_set<std::string> exports;
    for (const auto& c : mod.classes)    exports.insert(c.name);
    for (const auto& r : mod.records)    exports.insert(r.name);
    for (const auto& e : mod.enums)      exports.insert(e.name);
    // P43 #95/#98: a union's cases are its module's exports too (`import { Kind, Small } from "./kinds"`). Only the
    // first import statement of a module used to be validated, so this held for a re-import only.
    for (const auto& u : mod.unions) {
        exports.insert(u.name);
        for (const auto& c : u.cases) exports.insert(c.name);
    }
    for (const auto& i : mod.interfaces) exports.insert(i.name);
    for (const auto& v : mod.values)     exports.insert(v.name);
    for (const auto& f : mod.functions)  exports.insert(f.name);
    // P40 review r6: an extension is imported by its name too — the D16 scope check asks for exactly that
    // ("add it to `import { … }`"), and this list then refused the import ("has no export").
    for (const auto& x : mod.extensions) exports.insert(x.name);
    return exports;
}

void validateImportNames(const ImportDecl& imp, const std::unordered_set<std::string>& exports, DiagnosticBag& diags) {
    if (imp.names.empty()) return; // namespace / bare import: nothing to validate
    for (const auto& n : imp.names)
        if (!exports.count(n.name)) diags.error(imp.pos, "module '" + imp.path + "' has no export '" + n.name + "'");
}

// P40 D16 — module scoping. Every module of a closure merges into ONE unit for sema (a flat namespace), so
// without this pass a name a module never imported was visible to it anyway: std.strings' own
// `import "std.collections"` leaked `List` into user code that never imported it, and a user module saw every
// name of a module its import imported. ScopeRec records, while linking, which module imports what (and
// under which names); checkModuleScopes then refuses every name a USER module's source spells that its own
// imports do not make visible. Modules are told apart by their source file id (every token is stamped). It is
// a refusal layer over the flat namespace: it never changes what a valid program means.
struct ScopeImport {
    std::string canon;               // the imported module's canonical id ("std.collections", a user path)
    std::string spec;                // the specifier as written (messages)
    std::vector<std::string> names;  // a selective group; empty = every name (a bare or std import)
    SourcePos pos;                   // the import statement (P43 D15: two imports of one name are refused there)
    // P43 #95 (D7): the cases of each union `names` lists — importing a union makes its cases visible. Kept apart
    // from `names`: a case two imported unions share is an error only where it is used bare (ask for `Shape.Circle`).
    std::vector<std::string> implied;
};
struct ScopeRec {
    std::map<std::string, std::vector<ScopeImport>> edges; // importer canon ("" = the entry) -> its imports
    std::map<std::string, int> fileOf;                      // canon -> source file id
    std::set<std::string> userModules;                      // canon of every non-std module ("" = the entry)
    // P43 #98: each loaded module's exports, so a module imported again (a second statement, another importer)
    // has its listed names validated too without parsing it again.
    std::map<std::string, std::unordered_set<std::string>> exports;
};

// file id -> module canon (the SourceMap stores each module under its canon; id 1 is the entry, "").
static std::map<int, std::string> canonsOf(const SourceMap& src) {
    std::map<int, std::string> m;
    for (int i = 1; i < static_cast<int>(src.files.size()); ++i) m[i] = src.files[i];
    m[1] = "";
    return m;
}

// The D16 rule: is a declaration in file `fid`, spelled `name`, visible to the module of file `fromFile`?
// Writes the reason when not. Shared by the ScopeChecker's refusal pass and — P40 review A8 — sema's overload
// resolution, which must only consider the overloads the calling module can see (a never-imported overload
// used to win the call: C# bound it, TS emitted an unimported `check$i32`).
static bool scopeVisible(const ScopeRec& rec, int coreFile, const std::set<std::string>& ambient,
                  const std::map<int, std::string>& canonOf, int fromFile, int fid, const std::string& name,
                  std::string& why, bool anyName = false, bool implied = true) {
    if (fid == fromFile || fid == coreFile || fid == 0) return true;
    if (auto c = canonOf.find(fid); c != canonOf.end() && ambient.count(c->second)) return true;
    const auto from = canonOf.find(fromFile);
    if (from == canonOf.end() || !rec.userModules.count(from->second)) return true; // std code: flat namespace
    auto ed = rec.edges.find(from->second);
    if (ed != rec.edges.end()) {
        // P43 #98: every import statement of this module counts — `import { a } from "./m"` followed later by
        // `import { b } from "./m"` makes both visible. The first statement used to decide alone.
        const ScopeImport* firstOfModule = nullptr;
        for (const auto& imp : ed->second) {
            auto f = rec.fileOf.find(imp.canon);
            if (f == rec.fileOf.end() || f->second != fid) continue;
            if (anyName || imp.names.empty() ||
                std::find(imp.names.begin(), imp.names.end(), name) != imp.names.end() ||
                (implied && std::find(imp.implied.begin(), imp.implied.end(), name) != imp.implied.end()))
                return true;
            if (!firstOfModule) firstOfModule = &imp;
        }
        if (firstOfModule) {
            why = "'" + name + "' is declared in '" + firstOfModule->spec + "' but not imported — add it to `import { … } from \"" +
                  firstOfModule->spec + "\"`";
            return false;
        }
    }
    auto c = canonOf.find(fid);
    const std::string where = c != canonOf.end() ? c->second : std::string("another module");
    why = "'" + name + "' is declared in module '" + where + "', which this module does not import — add `import \"" +
          where + "\"` (an import makes names visible only to the module that writes it)";
    return false;
}

// What a user module may name: its own file, std.core, the ambient lib modules, and its direct imports (a
// selective import only for the names it lists).
class ScopeChecker {
public:
    ScopeChecker(const CompilationUnit& u, const ScopeRec& rec, int coreFile, const std::set<std::string>& ambient,
                 const SourceMap& src, DiagnosticBag& diags)
        : unit_(u), rec_(rec), coreFile_(coreFile), ambient_(ambient), src_(src), diags_(diags) {
        canonOf_ = canonsOf(src);
        auto note = [](auto& map, const std::string& n, int fid) { if (!n.empty()) map[n].push_back(fid); };
        for (const auto& d : u.records)    note(types_, d.name, d.pos.fileId);
        for (const auto& d : u.classes)    note(types_, d.name, d.pos.fileId);
        for (const auto& d : u.interfaces) note(types_, d.name, d.pos.fileId);
        for (const auto& d : u.enums)      note(types_, d.name, d.pos.fileId);
        for (const auto& d : u.unions) {
            note(types_, d.name, d.pos.fileId);
            for (const auto& c : d.cases) note(values_, c.name, d.pos.fileId);
        }
        for (const auto& d : u.values)     note(values_, d.name, d.pos.fileId);
        for (const auto& d : u.functions)
            if (!d.synthesized) note(values_, d.name, d.pos.fileId); // P44 D15: a helper is no name a module can reach
        for (const auto& d : u.extensions) note(exts_, extensionKey(d), d.pos.fileId); // P42 slice 6: the key (ast.hpp)
        for (const auto& d : u.classes)
            for (const auto& m : d.members) members_[d.name].insert(m.name);
        for (const auto& d : u.records) {
            for (const auto& m : d.members) members_[d.name].insert(m.name);
            for (const auto& f : d.fields) members_[d.name].insert(f.name);
        }
        for (const auto& d : u.interfaces)
            for (const auto& m : d.members) members_[d.name].insert(m.name);
        for (const auto& c : u.classes)
            for (const auto& m : c.members) note(statics_, c.name + "." + m.name, c.pos.fileId);
    }

    void run() {
        for (const auto& d : unit_.functions) {
            // P44 D15 (#103): a compiler-written helper names a payload type its module may never import (a setter
            // never did either: the D16 pass judges only what the user spelled, as it skips a desugared subtree).
            if (d.synthesized || !enter(d.pos.fileId)) continue;
            Locals loc(d.generics);
            for (const auto& p : d.params) { loc.names.insert(p.name); type(p.type, p.pos, loc); }
            type(d.returnType, d.namePos, loc);
            collect(d.body, loc);
            for (const auto& p : d.params) expr(p.defaultValue.get(), loc);
            stmts(d.body, loc);
        }
        for (const auto& d : unit_.extensions) {
            if (!enter(d.pos.fileId)) continue;
            Locals loc(d.generics);
            type(d.receiver, d.pos, loc);
            for (const auto& p : d.params) { loc.names.insert(p.name); type(p.type, p.pos, loc); }
            type(d.returnType, d.pos, loc);
            collect(d.body, loc);
            if (d.exprBody) collectExpr(d.exprBody.get(), loc);
            stmts(d.body, loc);
            expr(d.exprBody.get(), loc);
        }
        for (const auto& d : unit_.values) {
            if (!enter(d.pos.fileId)) continue;
            Locals loc({});
            if (d.hasType) type(d.type, d.pos, loc);
            collectExpr(d.init.get(), loc);
            expr(d.init.get(), loc);
        }
        for (const auto& d : unit_.records) {
            if (!enter(d.pos.fileId)) continue;
            Locals loc(d.generics);
            for (const auto& f : d.fields) type(f.type, d.pos, loc);
            for (const auto& b : d.bases) type(b, d.pos, loc);
            members(d.members, loc);
        }
        for (const auto& d : unit_.classes) {
            if (d.isExtern || !enter(d.pos.fileId)) continue;
            Locals loc(d.generics);
            for (const auto& b : d.bases) type(b, d.pos, loc);
            members(d.members, loc);
        }
        for (const auto& d : unit_.interfaces) {
            if (!enter(d.pos.fileId)) continue;
            Locals loc(d.generics);
            for (const auto& b : d.bases) type(b, d.pos, loc);
            members(d.members, loc);
        }
        for (const auto& d : unit_.unions) {
            if (!enter(d.pos.fileId)) continue;
            Locals loc(d.generics);
            for (const auto& c : d.cases)
                for (const auto& p : c.params) type(p.type, c.pos, loc);
        }
    }

private:
    // A flat per-declaration set of local names (params, lets, loop/catch/lambda/pattern binders): a local
    // that shares a global's name is never judged — at worst a leak goes unreported, never a false refusal.
    struct Locals {
        std::set<std::string> names;
        std::set<std::string> generics;
        explicit Locals(const std::vector<GenericParam>& gs) { for (const auto& g : gs) generics.insert(g.name); }
    };

    const CompilationUnit& unit_;
    const ScopeRec& rec_;
    int coreFile_;
    const std::set<std::string>& ambient_; // lib modules by canon (a lib module the user also imports
                                           // explicitly survives under the explicit import's file id)
    const SourceMap& src_;
    DiagnosticBag& diags_;
    std::map<int, std::string> canonOf_;
    std::map<std::string, std::vector<int>> types_, values_, exts_, statics_;
    std::map<std::string, std::set<std::string>> members_;
    std::string module_;   // the user module being checked (canon; "" = the entry)
    int file_ = 0;
    std::set<std::string> reported_;

    bool enter(int fileId) {
        auto it = canonOf_.find(fileId);
        if (it == canonOf_.end() || !rec_.userModules.count(it->second)) return false;
        module_ = it->second;
        file_ = fileId;
        return true;
    }

    // Is a declaration in file `fid`, spelled `name`, visible to the current module? Writes the reason.
    bool visible(int fid, const std::string& name, std::string& why, bool anyName = false) const {
        return scopeVisible(rec_, coreFile_, ambient_, canonOf_, file_, fid, name, why, anyName);
    }
    void judge(const std::map<std::string, std::vector<int>>& table, const std::string& key, const std::string& name,
               SourcePos pos, bool anyName = false) {
        auto it = table.find(key);
        if (it == table.end()) return;
        std::string why;
        for (int fid : it->second) if (visible(fid, name, why, anyName)) return;
        if (reported_.insert(std::to_string(pos.fileId) + ":" + std::to_string(pos.line) + ":" + std::to_string(pos.col) + name).second)
            diags_.error(pos, why);
    }

    static bool builtinType(const std::string& n) {
        static const std::set<std::string> b = {"i8", "i16", "i32", "i53", "i128", "i64", "u8", "u16", "u32", "u64", "f32", "f64",
                                                "bool", "string", "char", "unit"};
        return b.count(n) != 0;
    }
    // `pos` is the fallback (the enclosing declaration/statement) for a synthesized TypeRef; a spelled one points
    // the diagnostic at its own name (P40 review B10).
    void type(const TypeRef& t, SourcePos pos, const Locals& loc) {
        if (t.pos.line > 0) pos = t.pos;
        if (t.kind == TypeRef::Kind::Named && !t.name.empty() && !builtinType(t.name) && !loc.generics.count(t.name))
            judge(types_, t.name, t.name, pos);
        for (const auto& a : t.args) type(a, pos, loc);
        for (const auto& r : t.ret) type(r, pos, loc);
    }

    // ---- local collection ----
    void pattern(const Pattern& p, Locals& loc) {
        if (p.kind == PatKind::Binding && !values_.count(p.name)) loc.names.insert(p.name);
        for (const auto& s : p.sub) pattern(s, loc);
    }
    void collect(const std::vector<StmtPtr>& body, Locals& loc) {
        for (const auto& s : body) {
            if (!s) continue;
            if (s->kind == StmtKind::Let || s->kind == StmtKind::Use) loc.names.insert(s->name);
            for (const auto& n : s->tupleNames) loc.names.insert(n);
            if (s->kind == StmtKind::For) pattern(s->forBinding, loc);
            for (const auto& c : s->catches) { loc.names.insert(c.name); collectExpr(c.guard.get(), loc); collect(c.body, loc); }
            collectExpr(s->value.get(), loc);
            collectExpr(s->target.get(), loc);
            collect(s->thenBody, loc);
            collect(s->elseBody, loc);
            collect(s->finallyBody, loc);
        }
    }
    void collectExpr(const Expr* e, Locals& loc) {
        if (!e) return;
        for (const auto& p : e->params) loc.names.insert(p.name);
        if (e->kind == ExprKind::Is && !e->text.empty()) loc.names.insert(e->text);
        for (const auto& arm : e->arms) {
            pattern(arm.pattern, loc);
            collectExpr(arm.guard.get(), loc);
            collectExpr(arm.body.get(), loc);
            collect(arm.block, loc);
        }
        collectExpr(e->lhs.get(), loc);
        collectExpr(e->rhs.get(), loc);
        collectExpr(e->extra.get(), loc);
        for (const auto& a : e->args) collectExpr(a.get(), loc);
        for (const auto& f : e->fields) collectExpr(f.value.get(), loc);
        collect(e->block, loc);
    }

    // ---- reference checking ----
    void members(const std::vector<Member>& ms, const Locals& outer) {
        for (const auto& m : ms) {
            Locals loc = outer;
            for (const auto& g : m.generics) loc.generics.insert(g.name);
            for (const auto& p : m.params) { loc.names.insert(p.name); type(p.type, p.pos, loc); }
            if (m.hasSetter) loc.names.insert(m.setterParam);
            type(m.type, m.pos, loc);
            type(m.returnType, m.pos, loc);
            collect(m.body, loc);
            collect(m.setterBody, loc);
            collectExpr(m.exprBody.get(), loc);
            collectExpr(m.init.get(), loc);
            for (const auto& p : m.params) expr(p.defaultValue.get(), loc);
            stmts(m.body, loc);
            stmts(m.setterBody, loc);
            expr(m.exprBody.get(), loc);
            expr(m.init.get(), loc);
        }
    }
    void patternRefs(const Pattern& p, const Locals& loc) {
        if (!p.qualifier.empty()) // P43 #95: `Shape.Circle(r)` — the case is reached through its union (or enum)
            judge(types_, p.qualifier, p.qualifier, p.qualifierPos);
        else if ((p.kind == PatKind::Ctor || p.kind == PatKind::Binding) && !loc.names.count(p.name))
            judge(values_, p.name, p.name, p.pos);
        if (p.hasType) type(p.type, p.pos, loc);
        expr(p.literal.get(), loc);
        for (const auto& s : p.sub) patternRefs(s, loc);
    }
    void stmts(const std::vector<StmtPtr>& body, const Locals& loc) {
        for (const auto& s : body) {
            if (!s) continue;
            if (s->hasDeclType) type(s->declType, s->pos, loc);
            if (s->kind == StmtKind::For) patternRefs(s->forBinding, loc);
            expr(s->value.get(), loc);
            expr(s->target.get(), loc);
            stmts(s->thenBody, loc);
            stmts(s->elseBody, loc);
            for (const auto& c : s->catches) { type(c.type, c.pos, loc); expr(c.guard.get(), loc); stmts(c.body, loc); }
            stmts(s->finallyBody, loc);
        }
    }
    void expr(const Expr* e, const Locals& loc) {
        if (!e) return;
        if (e->synthesized) { // P42 D8: compiler-written below; the user spelled only the intrinsic's type arguments
            for (const auto& ta : e->typeArgs) type(ta, e->pos, loc);
            return;
        }
        switch (e->kind) {
            case ExprKind::Name:
                if (!e->caseQualifier.empty()) { // P43 #95: `Shape.Circle` — reached through the union
                    judge(types_, e->caseQualifier, e->caseQualifier, e->caseQualifierPos);
                    break;
                }
                if (e->staticOwner.empty() && !loc.names.count(e->text)) {
                    judge(values_, e->text, e->text, e->pos);
                    if (!builtinType(e->text) && !loc.generics.count(e->text)) judge(types_, e->text, e->text, e->pos);
                }
                break;
            case ExprKind::Member:
                if (e->lhs && e->lhs->kind == ExprKind::Name && !loc.names.count(e->lhs->text) &&
                    (types_.count(e->lhs->text) || builtinType(e->lhs->text))) {
                    // a static `Type.member`: visible with its declaring class — selectively imported by the
                    // type's name; a builtin type's statics (std's `extern class string`) with their module
                    judge(statics_, e->lhs->text + "." + e->text, e->lhs->text, e->pos, builtinType(e->lhs->text));
                } else if (e->lhs && e->lhs->type.kind == TypeRef::Kind::Named && !e->lhs->type.name.empty()) {
                    // an extension method on the receiver's type (a declared member wins, as in lowering)
                    const std::string& rt = e->lhs->type.name;
                    auto mm = members_.find(rt);
                    if (mm == members_.end() || !mm->second.count(e->text)) // P42 slice 6: the key sema resolved
                        judge(exts_, e->extKey.empty() ? rt + "." + e->text : extensionIdKey(e->extKey), e->text, e->pos);
                }
                break;
            default: break;
        }
        if (e->kind == ExprKind::Cast || e->kind == ExprKind::Is || e->kind == ExprKind::As) type(e->castType, e->pos, loc);
        for (const auto& ta : e->typeArgs) type(ta, e->pos, loc);
        for (const auto& p : e->params) type(p.type, e->pos, loc);
        for (const auto& arm : e->arms) {
            patternRefs(arm.pattern, loc);
            expr(arm.guard.get(), loc);
            expr(arm.body.get(), loc);
            stmts(arm.block, loc);
        }
        expr(e->lhs.get(), loc);
        expr(e->rhs.get(), loc);
        expr(e->extra.get(), loc);
        for (const auto& a : e->args) expr(a.get(), loc);
        for (const auto& f : e->fields) expr(f.value.get(), loc);
        stmts(e->block, loc);
    }
};

// Recursively resolve+load every module `unit` imports, merging each (and its transitive dependencies,
// dependencies-first) into `root`. `std.*` is served from the embedded registry; everything else goes
// through `resolver`. `visited` dedups; `stack` (the in-progress chain) detects import cycles.
void loadImports(CompilationUnit& root, const CompilationUnit& unit, const std::string& selfPath,
                 ModuleResolver* resolver, DiagnosticBag& diags,
                 std::unordered_set<std::string>& visited, std::vector<std::string>& stack, SourceMap* src,
                 ImportGraph* graph, ScopeRec* scope) {
    stack.push_back(selfPath);
    for (const auto& imp : unit.imports) {
        // #39e (⚑ PRD §2): a renaming (`{ a as b }`) or namespace (`* as ns`) import used to parse but then
        // resolve to nothing (a silent "undeclared name"). Modules merge into one flat namespace, which has
        // no place for an importer-local alias or a synthesized namespace object, so both forms are refused
        // out loud (§3.B) instead of miscompiling. A plain `import { a, b } from "…"` is unaffected.
        if (imp.isNamespace)
            diags.error(imp.pos, "Polyglot refuses a namespace import ('import * as " + imp.nsAlias +
                                     "') — import the members by name (`import { a, b } from \"" + imp.path +
                                     "\"`) instead (PRD §3.B)");
        for (const auto& n : imp.names)
            if (!n.alias.empty())
                diags.error(imp.pos, "Polyglot refuses a renaming import ('" + n.name + " as " + n.alias +
                                         "') — import '" + n.name + "' under its own name (PRD §3.B)");
        std::string source, canon;
        bool isStd = imp.path.rfind("std.", 0) == 0;
        if (isStd) { // first-party std: embedded, no IO
            const char* stdSrc = stdModuleSource(imp.path);
            if (!stdSrc) { diags.error(imp.pos, "unknown module '" + imp.path + "'"); continue; }
            source = stdSrc;
            canon = imp.path;
        } else { // user module: ask the resolver where it is (none => unresolvable); it is read below, once
            std::optional<std::string> located = resolver ? resolver->locate(imp.path, selfPath) : std::nullopt;
            if (!located) {
                const std::string why = resolver ? resolver->explain(imp.path, selfPath) : std::string();
                diags.error(imp.pos, "unknown module '" + imp.path + "'" + (why.empty() ? "" : ": " + why));
                continue;
            }
            canon = std::move(*located);
        }

        if (std::find(stack.begin(), stack.end(), canon) != stack.end()) {
            std::string chain;
            for (const auto& s : stack) chain += (s.empty() ? "<entry>" : s) + " -> ";
            diags.error(imp.pos, "import cycle: " + chain + canon);
            continue;
        }
        // §4.5 linking: record every USER cross-module reference (even a re-import of an already-loaded
        // module) so the importer emits an import statement for it. std imports are the inlined prelude.
        if (!isStd && graph) (*graph)[selfPath].push_back({canon, imp.names, imp.isNamespace, imp.nsAlias});
        if (scope) { // D16: what THIS module imports, and under which names
            ScopeImport si{canon, imp.path, {}, imp.pos};
            for (const auto& n : imp.names) si.names.push_back(n.name);
            scope->edges[selfPath].push_back(std::move(si));
            if (!isStd) scope->userModules.insert(canon);
        }
        if (!visited.insert(canon).second) { // already loaded (imported more than once)
            // P43 #98: a second statement (or another importer) names exports too; validate them as well.
            if (scope)
                if (auto ex = scope->exports.find(canon); ex != scope->exports.end())
                    validateImportNames(imp, ex->second, diags);
            continue;
        }
        if (!isStd) { // P42 R8: read only now — a module imported again was located, never re-read
            std::optional<std::string> text = resolver->read(canon);
            if (!text) { diags.error(imp.pos, "cannot read module '" + imp.path + "' (" + canon + ")"); continue; }
            source = std::move(*text);
        }

        int fileId = src ? src->add(canon) : 0; // stamp this module's tokens so its positions stay unambiguous
        if (scope) scope->fileOf[canon] = fileId;
        CompilationUnit mod; // P42 R8 (D16): parsed once per process, whichever closure reaches it first
        if (!parseCached(canon, source, fileId, diags, mod)) return;
        if (!isStd) // P47 S6: `mod` is this compile's own copy, so the cached parse keeps the imports as written
            for (const std::string& path : resolver->implicitImports(canon)) {
                if (std::any_of(mod.imports.begin(), mod.imports.end(), [&](const ImportDecl& d) { return d.path == path; })) continue;
                ImportDecl d;
                d.path = path;
                d.pos.fileId = fileId;
                d.pos.line = d.pos.col = 1;
                mod.imports.push_back(std::move(d));
            }

        {
            std::unordered_set<std::string> exports = exportsOf(mod);
            validateImportNames(imp, exports, diags);
            if (scope) scope->exports[canon] = std::move(exports);
        }
        loadImports(root, mod, canon, resolver, diags, visited, stack, src, graph, scope); // dependencies first (post-order)
        mergeDecls(mod, root, isStd ? kPreludeOrigin : canon); // std -> inlined prelude; user module -> its canon
    }
    stack.pop_back();
}

// Merge the always-on core prelude (Error/Iterable) into `unit`. Idempotent and user-shadow-safe: a core
// type already declared in `unit` (e.g. a user `class Error`) is left to collide in sema, not silently
// double-merged. Runs before any import linking so the core types are authoritative.
int linkCoreModule(CompilationUnit& unit, DiagnosticBag& diags, SourceMap* src) {
    const int coreFile = src ? src->add(kCoreModuleName) : 0;
    CompilationUnit core;
    if (!parseCached(kCoreModuleName, STD_CORE, coreFile, diags, core)) return coreFile;
    std::unordered_map<std::string, SourcePos> have;
    for (const auto& c : unit.classes) have.emplace(c.name, c.namePos.line ? c.namePos : c.pos);
    for (const auto& u : unit.unions)  have.emplace(u.name, u.pos);
    for (const auto& r : unit.records) have.emplace(r.name, r.namePos.line ? r.namePos : r.pos);
    for (const auto& i : unit.interfaces) have.emplace(i.name, i.namePos.line ? i.namePos : i.pos);
    for (const auto& e : unit.enums) have.emplace(e.name, e.pos);
    // P40 review r5 #16: a user type named like a core type (`class Error`) took the core type's place, so std
    // code that throws `Error(…)` constructed the USER class (C# CS1729, TS2554, a PHP redeclare fatal). The core
    // types are authoritative: the redeclaration is refused.
    auto refuse = [&](const std::string& name) {
        diags.error(have.at(name), "'" + name + "' redeclares the std core type '" + name + "' — the core types are "
                                   "always in scope (std code relies on them); rename it");
    };
    for (auto& c : core.classes) {
        if (have.count(c.name)) { refuse(c.name); continue; }
        c.originModule = kPreludeOrigin; unit.classes.push_back(std::move(c));
    }
    for (auto& u : core.unions) {
        if (have.count(u.name)) { refuse(u.name); continue; }
        u.originModule = kPreludeOrigin; unit.unions.push_back(std::move(u));
    }
    return coreFile;
}

// Resolve and merge the transitive closure of `unit`'s imports into it (see loadImports). `graph` (optional)
// collects the user cross-module import edges for §4.5 linking; nullptr = don't record (e.g. the lib prelude).
void linkModules(CompilationUnit& unit, ModuleResolver* resolver, DiagnosticBag& diags, SourceMap* src,
                 ImportGraph* graph = nullptr, ScopeRec* scope = nullptr) {
    std::unordered_set<std::string> visited;
    std::vector<std::string> stack;
    loadImports(unit, unit, "", resolver, diags, visited, stack, src, graph, scope);
}

// A stable identity string for a type (so a lib function only shadows a user function of the SAME signature,
// letting user overloads of a lib function coexist).
std::string typeKey(const TypeRef& t) {
    std::string s = t.name;
    if (t.nullable) s += "?";
    if (!t.args.empty()) { s += "<"; for (const auto& a : t.args) s += typeKey(a) + ","; s += ">"; }
    return s;
}
std::string fnSigKey(const std::string& name, const std::vector<Param>& ps) {
    std::string s = name + "(";
    for (const auto& p : ps) s += typeKey(p.type) + ",";
    return s + ")";
}

// Auto-import the `lib` prelude. Each entry ("io" -> std.io) is linked whole-module into a staging unit,
// then its declarations are merged into `unit` ONLY where they don't shadow an existing identity — a user
// declaration or an explicitly-imported one (functions compared by name+signature, so user overloads of a
// lib function survive). Shadowed lib decls are dropped SILENTLY (ambient, lowest priority). A name exported
// by two different lib entries is left to collide in sema (a prelude must be internally consistent).
void mergeUnshadowed(CompilationUnit& unit, CompilationUnit& staging);
void linkLibModules(CompilationUnit& unit, const LibConfig& lib, ModuleResolver* resolver, DiagnosticBag& diags,
                    SourceMap* src, std::set<std::string>* ambient = nullptr,
                    std::map<std::string, std::set<std::string>>* libEdges = nullptr) {
    if (lib.libs.empty()) return;

    CompilationUnit staging;
    for (const auto& name : lib.libs) {
        ImportDecl d;
        // A bare word ("io") is sugar for the std module `std.io`; a qualified name ("acme.physics") is a
        // full specifier used as-is — resolved through the same chain as `import` (std registry, then the
        // resolver / plugin registry). So a third-party plugin auto-imports by its own namespace, no
        // per-publisher special-casing.
        d.path = name.find('.') != std::string::npos ? name : "std." + name;
        staging.imports.push_back(std::move(d));
    }
    ScopeRec libScope;
    linkModules(staging, resolver, diags, src, nullptr, &libScope); // stamp lib modules so their symbols get fileIds (std click-through)
    if (diags.hasErrors()) return;
    // D16: the lib entries themselves are ambient (visible to every user module) — not what THEY import.
    if (ambient)
        for (const auto& imp : libScope.edges[""]) ambient->insert(imp.canon);
    if (libEdges) // P43 D16 (slice 14): what the lib modules import in turn (std.io -> std.binary)
        for (const auto& [importer, imps] : libScope.edges)
            if (!importer.empty())
                for (const auto& imp : imps) (*libEdges)[importer].insert(imp.canon);
    mergeUnshadowed(unit, staging);
}

// The type names one declaration mentions: in its signatures, bases, bounds and receiver, and in its bodies (a
// constructor call `List<T>()` and a static access `Math.isNaN` are Name expressions). Its own type parameters are
// left out. mergeUnshadowed uses it to tell which lib declarations a shadowed lib type takes with it.
struct DeclTypeNames {
    std::set<std::string> names;
    std::set<std::string> own; // the declaration's type parameters

    void type(const TypeRef& t) {
        if (t.kind == TypeRef::Kind::Named && !t.name.empty() && !own.count(t.name)) names.insert(t.name);
        for (const auto& a : t.args) type(a);
        for (const auto& r : t.ret) type(r);
    }
    void generics(const std::vector<GenericParam>& gs) {
        for (const auto& g : gs) own.insert(g.name);
        for (const auto& g : gs) for (const auto& b : g.bounds) type(b);
    }
    void pattern(const Pattern& p) {
        if (p.kind == PatKind::Ctor && !p.name.empty()) names.insert(p.name);
        if (p.hasType) type(p.type);
        expr(p.literal.get());
        for (const auto& s : p.sub) pattern(s);
    }
    void expr(const Expr* e) {
        if (!e) return;
        if (e->kind == ExprKind::Name && !own.count(e->text)) names.insert(e->text);
        for (const auto& t : e->typeArgs) type(t);
        type(e->castType);
        expr(e->lhs.get());
        expr(e->rhs.get());
        expr(e->extra.get());
        for (const auto& a : e->args) expr(a.get());
        params(e->params);
        stmts(e->block);
        for (const auto& f : e->fields) expr(f.value.get());
        for (const auto& arm : e->arms) {
            pattern(arm.pattern);
            expr(arm.guard.get());
            expr(arm.body.get());
            stmts(arm.block);
        }
    }
    void stmts(const std::vector<StmtPtr>& body) {
        for (const auto& s : body) {
            if (!s) continue;
            if (s->hasDeclType) type(s->declType);
            expr(s->value.get());
            expr(s->target.get());
            pattern(s->forBinding);
            stmts(s->thenBody);
            stmts(s->elseBody);
            for (const auto& c : s->catches) { type(c.type); expr(c.guard.get()); stmts(c.body); }
            stmts(s->finallyBody);
        }
    }
    void params(const std::vector<Param>& ps) {
        for (const auto& p : ps) { type(p.type); expr(p.defaultValue.get()); }
    }
    void members(const std::vector<Member>& ms) {
        for (const auto& m : ms) {
            const std::set<std::string> outer = own;
            generics(m.generics);
            type(m.type);
            type(m.returnType);
            params(m.params);
            expr(m.init.get());
            expr(m.exprBody.get());
            stmts(m.body);
            stmts(m.setterBody);
            own = outer;
        }
    }
};

// Merge a linked staging unit's declarations into `unit` as prelude, skipping every identity `unit` already has: a
// user declaration or an explicitly imported one (functions compared by name and signature, so a user overload of
// a lib function survives). A skipped declaration is dropped silently.
// P42 slice 6: a lib declaration that mentions a lib TYPE the user shadows is dropped with it, transitively. Its
// body was written against the lib's type, so with the user's in its place it would not check (std.collections'
// `Set` and `Queue` are built on `List`; a user `record List` shadowing the lib's took them down). Shadowing a lib
// type takes everything in the lib that depends on it.
void mergeUnshadowed(CompilationUnit& unit, CompilationUnit& staging) {
    std::unordered_set<std::string> types, values, fns, exts;
    for (const auto& d : unit.records)    types.insert(d.name);
    for (const auto& d : unit.classes)    types.insert(d.name);
    for (const auto& d : unit.interfaces) types.insert(d.name);
    for (const auto& d : unit.enums)      types.insert(d.name);
    for (const auto& d : unit.unions)     types.insert(d.name);
    for (const auto& v : unit.values)     values.insert(v.name);
    for (const auto& f : unit.functions)  fns.insert(fnSigKey(f.name, f.params));
    // P42 slice 6: an extension's identity before sema has lifted its receiver's type variables. A receiver whose
    // type-argument leaves all name known types (builtin, or declared on either side) is a specialization, keyed by
    // its spelling (`List<i32>.sum`); any other is generic and keyed by its name, so a user `List<U>.second` still
    // shadows a lib `List<T>.second` (the same key sema computes once the variables are lifted).
    std::unordered_set<std::string> known = types;
    for (const auto& d : staging.records)    known.insert(d.name);
    for (const auto& d : staging.classes)    known.insert(d.name);
    for (const auto& d : staging.interfaces) known.insert(d.name);
    for (const auto& d : staging.enums)      known.insert(d.name);
    for (const auto& d : staging.unions)     known.insert(d.name);
    static const std::set<std::string> builtin = {"i8", "i16", "i32", "i53", "i128", "i64", "u8", "u16", "u32", "u64", "f32", "f64",
                                                  "bool", "string", "char", "unit"};
    auto concrete = [&](auto& self, const TypeRef& t) -> bool {
        for (const auto& a : t.args) {
            if (a.kind == TypeRef::Kind::Named && a.args.empty() && !builtin.count(a.name) && !known.count(a.name)) return false;
            if (!self(self, a)) return false;
        }
        for (const auto& r : t.ret) if (!self(self, r)) return false;
        return true;
    };
    auto extIdentity = [&](const ExtensionDecl& e) {
        return !e.receiver.args.empty() && concrete(concrete, e.receiver) ? extensionKey(e.receiver, {}, e.name)
                                                                          : e.receiver.name + "." + e.name;
    };
    for (const auto& e : unit.extensions) exts.insert(extIdentity(e));

    // The lib names that are gone: each lib type the user shadows, then (to a fixpoint) each lib declaration that
    // mentions a gone name. Only a declaration that drops out because of a dependency is gone in turn; a lib value
    // or function the user replaces keeps its callers, which bind to the user's (same name and signature).
    // A std module the program imports itself is already in `unit` with the prelude origin: the same declarations,
    // so a lib copy skipped as a duplicate of one is not a shadowing.
    std::unordered_set<std::string> userTypes;
    auto noteUser = [&](const std::string& n, const std::string& origin) { if (!ir::isPreludeOrigin(origin)) userTypes.insert(n); };
    for (const auto& d : unit.records)    noteUser(d.name, d.originModule);
    for (const auto& d : unit.classes)    noteUser(d.name, d.originModule);
    for (const auto& d : unit.interfaces) noteUser(d.name, d.originModule);
    for (const auto& d : unit.enums)      noteUser(d.name, d.originModule);
    for (const auto& d : unit.unions)     noteUser(d.name, d.originModule);
    std::set<std::string> gone;
    auto shadowedType = [&](const std::string& n) { if (userTypes.count(n)) gone.insert(n); };
    for (const auto& d : staging.records)    shadowedType(d.name);
    for (const auto& d : staging.classes)    shadowedType(d.name);
    for (const auto& d : staging.interfaces) shadowedType(d.name);
    for (const auto& d : staging.enums)      shadowedType(d.name);
    for (const auto& d : staging.unions)     shadowedType(d.name);
    struct Dep { std::set<std::string> refs; std::string name; bool dropped = false; };
    std::vector<Dep> recDeps, clsDeps, ifcDeps, uniDeps, valDeps, fnDeps, extDeps;
    if (!gone.empty()) {
        for (const auto& d : staging.records) {
            DeclTypeNames s;
            s.generics(d.generics);
            s.params(d.fields);
            for (const auto& b : d.bases) s.type(b);
            s.members(d.members);
            recDeps.push_back({std::move(s.names), d.name});
        }
        for (const auto& d : staging.classes) {
            DeclTypeNames s;
            s.generics(d.generics);
            for (const auto& b : d.bases) s.type(b);
            s.members(d.members);
            clsDeps.push_back({std::move(s.names), d.name});
        }
        for (const auto& d : staging.interfaces) {
            DeclTypeNames s;
            s.generics(d.generics);
            for (const auto& b : d.bases) s.type(b);
            s.members(d.members);
            ifcDeps.push_back({std::move(s.names), d.name});
        }
        for (const auto& d : staging.unions) {
            DeclTypeNames s;
            s.generics(d.generics);
            for (const auto& c : d.cases) s.params(c.params);
            uniDeps.push_back({std::move(s.names), d.name});
        }
        for (const auto& v : staging.values) {
            DeclTypeNames s;
            if (v.hasType) s.type(v.type);
            s.expr(v.init.get());
            valDeps.push_back({std::move(s.names), v.name});
        }
        for (const auto& f : staging.functions) {
            DeclTypeNames s;
            s.generics(f.generics);
            s.params(f.params);
            s.type(f.returnType);
            s.stmts(f.body);
            fnDeps.push_back({std::move(s.names), f.name});
        }
        for (const auto& e : staging.extensions) {
            DeclTypeNames s;
            s.generics(e.generics);
            s.type(e.receiver);
            s.params(e.params);
            s.type(e.returnType);
            s.stmts(e.body);
            s.expr(e.exprBody.get());
            extDeps.push_back({std::move(s.names), ""}); // called as a member, never by a bare name
        }
        for (bool changed = true; changed;) {
            changed = false;
            for (auto* deps : {&recDeps, &clsDeps, &ifcDeps, &uniDeps, &valDeps, &fnDeps, &extDeps})
                for (auto& dp : *deps) {
                    if (dp.dropped || (!dp.name.empty() && gone.count(dp.name))) continue;
                    for (const auto& r : dp.refs)
                        if (gone.count(r)) {
                            dp.dropped = true;
                            if (!dp.name.empty()) gone.insert(dp.name);
                            changed = true;
                            break;
                        }
                }
        }
    }
    auto dropped = [](const std::vector<Dep>& deps, std::size_t i) { return i < deps.size() && deps[i].dropped; };

    for (std::size_t i = 0; i < staging.records.size(); ++i) {
        auto& d = staging.records[i];
        if (!types.count(d.name) && !dropped(recDeps, i)) { d.originModule = kPreludeOrigin; unit.records.push_back(std::move(d)); }
    }
    for (std::size_t i = 0; i < staging.classes.size(); ++i) {
        auto& d = staging.classes[i];
        if (!types.count(d.name) && !dropped(clsDeps, i)) { d.originModule = kPreludeOrigin; unit.classes.push_back(std::move(d)); }
    }
    for (std::size_t i = 0; i < staging.interfaces.size(); ++i) {
        auto& d = staging.interfaces[i];
        if (!types.count(d.name) && !dropped(ifcDeps, i)) { d.originModule = kPreludeOrigin; unit.interfaces.push_back(std::move(d)); }
    }
    for (auto& d : staging.enums) if (!types.count(d.name)) { d.originModule = kPreludeOrigin; unit.enums.push_back(std::move(d)); }
    for (std::size_t i = 0; i < staging.unions.size(); ++i) {
        auto& d = staging.unions[i];
        if (!types.count(d.name) && !dropped(uniDeps, i)) { d.originModule = kPreludeOrigin; unit.unions.push_back(std::move(d)); }
    }
    for (std::size_t i = 0; i < staging.values.size(); ++i) {
        auto& v = staging.values[i];
        if (!values.count(v.name) && !dropped(valDeps, i)) { v.originModule = kPreludeOrigin; unit.values.push_back(std::move(v)); }
    }
    for (std::size_t i = 0; i < staging.functions.size(); ++i) {
        auto& f = staging.functions[i];
        if (!fns.count(fnSigKey(f.name, f.params)) && !dropped(fnDeps, i)) {
            f.originModule = kPreludeOrigin;
            unit.functions.push_back(std::move(f));
        }
    }
    for (std::size_t i = 0; i < staging.extensions.size(); ++i) {
        auto& e = staging.extensions[i];
        if (!exts.count(extIdentity(e)) && !dropped(extDeps, i)) { e.originModule = kPreludeOrigin; unit.extensions.push_back(std::move(e)); }
    }
}

// P42 D8: link a std module the compiler itself needs (std.meta, for the `Meta.members` desugaring) when no module
// imported it. Not ambient: user code still imports its names to spell them; only the desugared code reaches them.
// Each module gets its own fileId (src), so D21 gives it its own output file when the emitted code reaches it.
void linkImplicitStd(CompilationUnit& unit, const std::string& module, ModuleResolver* resolver, DiagnosticBag& diags,
                     SourceMap* src, std::map<std::string, std::set<std::string>>* edges = nullptr) {
    CompilationUnit staging;
    ImportDecl d;
    d.path = module;
    staging.imports.push_back(std::move(d));
    ScopeRec linked;
    linkModules(staging, resolver, diags, src, nullptr, &linked);
    if (diags.hasErrors()) return;
    if (edges) // P43 D16 (slice 14): what the module imports in turn (its own importer, the staging entry, is no module)
        for (const auto& [importer, imps] : linked.edges)
            if (!importer.empty())
                for (const auto& imp : imps) (*edges)[importer].insert(imp.canon);
    mergeUnshadowed(unit, staging);
}

// Does any body in `unit` call `Meta.members` / `Meta.memberGroups`? An AST scan before sema (the desugaring needs
// std.meta's declarations in the unit when it runs). A `Meta` the user declares is checked in sema; linking
// std.meta for it anyway costs nothing, since nothing reaches it.
struct MetaTableScan {
    bool found = false;
    void expr(const Expr* e) {
        if (!e || found) return;
        if (e->kind == ExprKind::Call && e->lhs && e->lhs->kind == ExprKind::Member && e->lhs->lhs &&
            e->lhs->lhs->kind == ExprKind::Name && e->lhs->lhs->text == "Meta" &&
            (e->lhs->text == "members" || e->lhs->text == "memberGroups")) {
            found = true;
            return;
        }
        expr(e->lhs.get());
        expr(e->rhs.get());
        expr(e->extra.get());
        for (const auto& a : e->args) expr(a.get());
        for (const auto& p : e->params) expr(p.defaultValue.get());
        stmts(e->block);
        for (const auto& f : e->fields) expr(f.value.get());
        for (const auto& arm : e->arms) {
            expr(arm.guard.get());
            expr(arm.body.get());
            stmts(arm.block);
        }
    }
    void stmts(const std::vector<StmtPtr>& body) {
        for (const auto& s : body) {
            if (!s || found) continue;
            expr(s->value.get());
            expr(s->target.get());
            stmts(s->thenBody);
            stmts(s->elseBody);
            for (const auto& c : s->catches) { expr(c.guard.get()); stmts(c.body); }
            stmts(s->finallyBody);
        }
    }
    void params(const std::vector<Param>& ps) { for (const auto& p : ps) expr(p.defaultValue.get()); }
    void members(const std::vector<Member>& ms) {
        for (const auto& m : ms) {
            params(m.params);
            expr(m.init.get());
            expr(m.exprBody.get());
            stmts(m.body);
            stmts(m.setterBody);
        }
    }
    bool run(const CompilationUnit& u) { return !users(u).empty(); }
    // P43 D16 (slice 14): the modules (declaration origins) whose own bodies call it — std.meta is, in effect, an import
    // of exactly these, so what a module's file names of std.meta never depends on another module.
    std::set<std::string> users(const CompilationUnit& u) {
        std::set<std::string> out;
        auto one = [&](const std::string& origin, const auto& scan) {
            if (out.count(origin)) return;
            found = false;
            scan();
            if (found) out.insert(origin);
        };
        for (const auto& f : u.functions) one(f.originModule, [&] { params(f.params); stmts(f.body); });
        for (const auto& x : u.extensions) one(x.originModule, [&] { params(x.params); stmts(x.body); expr(x.exprBody.get()); });
        for (const auto& v : u.values) one(v.originModule, [&] { expr(v.init.get()); });
        for (const auto& r : u.records) one(r.originModule, [&] { params(r.fields); members(r.members); });
        for (const auto& c : u.classes) one(c.originModule, [&] { members(c.members); });
        for (const auto& i : u.interfaces) one(i.originModule, [&] { members(i.members); });
        found = !out.empty();
        return out;
    }
};

} // namespace

// P43 D15 (issue #86): module-scoped names by IDENTITY (declkey.hpp). Runs on the linked unit, before sema. Every user
// declaration of a type, union case or module value takes its declaration key as its name; the import lists name keys;
// and every reference a user module spells — a type, a name, a constructor pattern, an attribute — becomes the key of
// the declaration that module sees, by the D16 rule (scopeVisible). From here on every table of sema, lowering and the
// emitter tells two same-named declarations apart by construction; keys leave only through declkey::strip.
//
// Locals are tracked with sema's own scopes (a `let` after its initializer, `is` bindings in the `if` scope, …), so a
// local that shadows a module value is left alone, and each position resolves in sema's order: a plain name finds a
// local, then a module value or union case; a callee a local, then a type or case, then a function, then a value; the
// left side of `X.m` a type before anything else. sema re-checks each decision (checkName, through keyOf): a key where
// sema finds a local, or a bare name where the module sees a user value, is an internal error — never a silent pick.
//
// A module that sees two declarations of one name is the D15 error: at its own declaration (another one is imported,
// or is a core/lib name every module sees), at a second import of the name, or at a use two whole-module imports make
// ambiguous. Functions stay overload sets by name (sema filters them by the same visibility).
class ModuleNamer {
public:
    ModuleNamer(CompilationUnit& u, ScopeRec& rec, ImportGraph* graph, int coreFile, const std::set<std::string>& ambient,
                const SourceMap& src, DiagnosticBag& diags)
        : unit_(u), rec_(rec), graph_(graph), coreFile_(coreFile), ambient_(ambient), src_(src), diags_(diags),
          canonOf_(canonsOf(src)) {}

    void run() {
        index();
        keyDeclarations();
        keyImports();
        checkDeclarations();
        checkImports();
        walkAll();
    }

    // sema's cross-check: the key of the user module value or union case (and, with `types`, the user type) named
    // `name` that the module of `fromFile` sees; "" when it sees none, or for std code (std names stay bare).
    std::string keyOf(int fromFile, const std::string& name, bool types) const {
        if (!isUser(fromFile)) return {};
        auto it = byName_.find(name);
        if (it == byName_.end()) return {};
        for (const auto& d : it->second)
            if (d.user && (types || d.space != Space::Type) && visibleFrom(fromFile, d)) return d.key;
        return {};
    }

private:
    enum class Space { Type, Case, Value };
    struct Decl {
        std::string key; // the declaration key (a user declaration) or the bare name (std, core)
        int file = 0;
        Space space = Space::Type;
        SourcePos pos;
        bool user = false;
    };

    CompilationUnit& unit_;
    ScopeRec& rec_;
    ImportGraph* graph_;
    int coreFile_;
    const std::set<std::string>& ambient_;
    const SourceMap& src_;
    DiagnosticBag& diags_;
    std::map<int, std::string> canonOf_;
    std::map<std::string, std::vector<Decl>> byName_; // source name -> every non-function declaration of it
    std::unordered_set<std::string> fnNames_;          // every function name of the closure (sema's fns_)
    std::set<std::pair<int, std::string>> callables_;  // (file, name) of every function and extension
    // P43 #95: each union's cases (by union key: source name, case key), and each case's union (source name)
    std::map<std::string, std::vector<std::pair<std::string, std::string>>> casesOf_;
    std::map<std::string, std::string> unionOfCase_;
    std::set<std::pair<int, std::string>> reported_;   // (module file, source name): one D15 error each

    std::vector<std::unordered_set<std::string>> frames_;   // local scopes, innermost last
    std::vector<std::unordered_set<std::string>> generics_; // type parameters in scope
    int file_ = 0;                                          // the user module being walked

    static bool builtin(const std::string& n) {
        static const std::set<std::string> b = {"i8", "i16", "i32", "i53", "i128", "i64", "u8", "u16", "u32", "u64", "f32", "f64",
                                                "bool", "string", "char", "unit"};
        return b.count(n) != 0;
    }
    bool isUser(int fid) const {
        auto c = canonOf_.find(fid);
        return fid > 0 && c != canonOf_.end() && rec_.userModules.count(c->second) != 0;
    }
    bool visibleFrom(int from, const Decl& d, bool implied = true) const {
        std::string why;
        return scopeVisible(rec_, coreFile_, ambient_, canonOf_, from, d.file, d.key, why, false, implied);
    }
    std::string describe(int fid) const {
        if (fid >= 1 && fid < static_cast<int>(src_.files.size()) && !src_.files[fid].empty()) return src_.files[fid];
        auto c = canonOf_.find(fid);
        return c == canonOf_.end() ? std::string("?") : c->second;
    }
    // How module `from` comes to see declaration `d` (for the D15 message).
    std::string seenVia(const Decl& d) const {
        if (d.file == coreFile_) return "std.core declares it for every module";
        if (auto c = canonOf_.find(d.file); c != canonOf_.end() && ambient_.count(c->second))
            return "the lib module '" + c->second + "' declares it for every module";
        return "it is imported from '" + describe(d.file) + "'";
    }

    // ---- the declarations ----
    bool keyedClass(const ClassDecl& d) const { return !(d.isExtern && builtin(d.name)); } // a builtin's member carrier
    void index() {
        auto add = [&](const std::string& n, int fid, SourcePos pos, Space sp) {
            if (n.empty()) return;
            Decl d;
            d.file = fid;
            d.user = isUser(fid);
            d.key = d.user ? declkey::make(n, fid) : n;
            d.space = sp;
            d.pos = pos;
            byName_[n].push_back(std::move(d));
        };
        for (const auto& d : unit_.records) add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Type);
        for (const auto& d : unit_.classes)
            if (keyedClass(d)) add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Type);
        for (const auto& d : unit_.interfaces) add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Type);
        for (const auto& d : unit_.enums) add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Type);
        for (const auto& d : unit_.externAttrs) add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Type);
        for (const auto& d : unit_.unions) {
            add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Type);
            const std::string unionKey = isUser(d.pos.fileId) ? declkey::make(d.name, d.pos.fileId) : d.name;
            auto& cases = casesOf_[unionKey];
            for (const auto& c : d.cases) {
                add(c.name, d.pos.fileId, c.pos.line ? c.pos : d.pos, Space::Case);
                const std::string caseKey = isUser(d.pos.fileId) ? declkey::make(c.name, d.pos.fileId) : c.name;
                cases.push_back({c.name, caseKey});
                unionOfCase_[caseKey] = d.name;
            }
        }
        for (const auto& d : unit_.values) add(d.name, d.pos.fileId, d.namePos.line ? d.namePos : d.pos, Space::Value);
        for (const auto& f : unit_.functions) {
            fnNames_.insert(f.name);
            callables_.insert({f.pos.fileId, f.name});
        }
        for (const auto& x : unit_.extensions) callables_.insert({x.pos.fileId, x.name});
    }
    void keyDeclarations() {
        auto rekey = [&](std::string& n, int fid) {
            if (!n.empty() && isUser(fid)) n = declkey::make(n, fid);
        };
        for (auto& d : unit_.records) rekey(d.name, d.pos.fileId);
        for (auto& d : unit_.classes)
            if (keyedClass(d)) rekey(d.name, d.pos.fileId);
        for (auto& d : unit_.interfaces) rekey(d.name, d.pos.fileId);
        for (auto& d : unit_.enums) rekey(d.name, d.pos.fileId);
        for (auto& d : unit_.externAttrs) rekey(d.name, d.pos.fileId);
        for (auto& d : unit_.unions) {
            for (auto& c : d.cases) rekey(c.name, d.pos.fileId);
            rekey(d.name, d.pos.fileId);
        }
        for (auto& d : unit_.values) rekey(d.name, d.pos.fileId);
    }
    // The key of the type, case or value module `fid` declares as `n`; `n` itself for a function, a std name or none.
    std::string keyIn(int fid, const std::string& n) const {
        auto it = byName_.find(n);
        if (it != byName_.end())
            for (const auto& d : it->second)
                if (d.file == fid && d.user) return d.key;
        return n;
    }
    // Does an import-list entry name a type, case or value of module `fid` (not a function or extension)? A user one
    // is listed by its key; a bare entry of a user module is its callables of that name (see `listed`).
    bool declaresIn(int fid, const std::string& keyOrName) const {
        if (declkey::isKey(keyOrName)) return true;
        auto it = byName_.find(keyOrName);
        if (it != byName_.end())
            for (const auto& d : it->second)
                if (d.file == fid && !d.user) return true;
        return false;
    }
    // What `import { n }` from module `fid` names: every declaration of `n` there — the type, case or value by its key,
    // and its functions and extensions by the bare name they keep (P40 review r7: `import { scale }` brings the value
    // `scale` and the extension `i32.scale` alike).
    std::vector<std::string> listed(int fid, const std::string& n) const {
        std::vector<std::string> out{keyIn(fid, n)};
        if (out.front() != n && callables_.count({fid, n})) out.push_back(n);
        return out;
    }
    void keyImports() {
        for (auto& [importer, imps] : rec_.edges)
            for (auto& imp : imps)
                if (auto f = rec_.fileOf.find(imp.canon); f != rec_.fileOf.end()) {
                    std::vector<std::string> names;
                    for (const auto& n : imp.names)
                        for (auto& x : listed(f->second, n)) {
                            // P43 #95 (D7): importing a union makes its cases visible
                            if (auto cs = casesOf_.find(x); cs != casesOf_.end())
                                for (const auto& c : cs->second) imp.implied.push_back(c.second);
                            names.push_back(std::move(x));
                        }
                    imp.names = std::move(names);
                }
        if (graph_)
            for (auto& [importer, edges] : *graph_)
                for (auto& ri : edges)
                    if (auto f = rec_.fileOf.find(ri.fromCanon); f != rec_.fileOf.end()) {
                        std::vector<ImportName> names;
                        for (const auto& n : ri.names)
                            for (auto& x : listed(f->second, n.name)) {
                                ImportName c = n;
                                c.name = std::move(x);
                                names.push_back(std::move(c));
                            }
                        ri.names = std::move(names);
                    }
    }
    // D15 at a declaration: its module also sees another declaration of the name (imported, core or lib).
    void checkDeclarations() {
        for (const auto& [name, decls] : byName_)
            for (const auto& d : decls) {
                if (!d.user) continue;
                for (const auto& o : decls) {
                    // A case another union import brings is no clash here (P43 D7): only a bare use of it is.
                    if (o.file == d.file || !visibleFrom(d.file, o, /*implied=*/false)) continue;
                    if (reported_.insert({d.file, name}).second)
                        diags_.error(d.pos, "'" + name + "' is declared in this module, and " + seenVia(o) +
                                                " — a module may see only one declaration of a name; rename one" +
                                                (o.user ? " or do not import the other" : ""));
                    break;
                }
            }
    }
    // D15 at an import: a second import statement brings another declaration of a name the module already imports.
    void checkImports() {
        for (const auto& [importer, imps] : rec_.edges) {
            if (!rec_.userModules.count(importer)) continue;
            auto self = rec_.fileOf.find(importer);
            const int selfFile = importer.empty() ? 1 : (self == rec_.fileOf.end() ? 0 : self->second);
            std::map<std::string, std::pair<std::string, const ScopeImport*>> first; // source name -> (key, import)
            for (const auto& imp : imps) {
                auto f = rec_.fileOf.find(imp.canon);
                if (f == rec_.fileOf.end()) continue;
                for (const auto& k : imp.names) {
                    if (!declaresIn(f->second, k)) continue; // a function: overload sets merge
                    const std::string n = declkey::strip(k);
                    auto [it, fresh] = first.emplace(n, std::make_pair(k, &imp));
                    if (!fresh && it->second.first != k && reported_.insert({selfFile, n}).second)
                        diags_.error(imp.pos, "'" + n + "' is imported from both '" + it->second.second->spec + "' and '" +
                                                  imp.spec + "' — a module may see only one declaration of a name; import "
                                                  "it from one of them");
                }
            }
        }
    }

    // ---- the references ----
    void push() { frames_.emplace_back(); }
    void pop() { frames_.pop_back(); }
    void declare(const std::string& n) {
        if (!frames_.empty() && !n.empty()) frames_.back().insert(n);
    }
    bool local(const std::string& n) const {
        for (auto it = frames_.rbegin(); it != frames_.rend(); ++it)
            if (it->count(n)) return true;
        return false;
    }
    bool generic(const std::string& n) const {
        for (auto it = generics_.rbegin(); it != generics_.rend(); ++it)
            if (it->count(n)) return true;
        return false;
    }
    void pushGenerics(std::vector<GenericParam>& gs) {
        std::unordered_set<std::string> names;
        for (const auto& g : gs) names.insert(g.name);
        generics_.push_back(std::move(names));
        for (auto& g : gs)
            for (auto& b : g.bounds) type(b);
    }

    // The declaration a name in `spaces` denotes for the current module: the one it sees (two is the D15 error, the
    // module's own preferred), else — when `invisibleOk` — the only one there is (the scope pass then reports the
    // missing import, D16). nullopt when no declaration of those spaces carries the name.
    std::optional<std::string> pick(const std::string& n, SourcePos pos, std::initializer_list<Space> spaces,
                                    bool invisibleOk) {
        auto it = byName_.find(n);
        if (it == byName_.end()) return std::nullopt;
        std::vector<const Decl*> seen;
        const Decl* firstAny = nullptr;
        for (const auto& d : it->second) {
            if (std::find(spaces.begin(), spaces.end(), d.space) == spaces.end()) continue;
            if (!firstAny) firstAny = &d;
            if (visibleFrom(file_, d)) seen.push_back(&d);
        }
        // Within one module the spaces resolve in sema's order (the first listed wins: a value before a case).
        auto best = [&](int file) -> const Decl* {
            for (Space sp : spaces)
                for (const Decl* d : seen)
                    if (d->file == file && d->space == sp) return d;
            return nullptr;
        };
        std::set<int> files;
        for (const Decl* d : seen) files.insert(d->file);
        if (files.size() > 1) {
            bool allCases = true;
            for (const Decl* d : seen) allCases = allCases && d->space == Space::Case;
            if (reported_.insert({file_, n}).second) {
                std::string list;
                if (allCases) { // P43 #95 (D7): name the union
                    for (const Decl* d : seen) {
                        auto u = unionOfCase_.find(d->key);
                        list += (list.empty() ? "" : " or ") + std::string("`") +
                                (u == unionOfCase_.end() ? std::string("?") : u->second) + "." + n + "` ('" +
                                describe(d->file) + "')";
                    }
                    diags_.error(pos, "'" + n + "' is a case of more than one union this module sees — write it "
                                          "qualified: " + list);
                } else {
                    for (int f : files) list += (list.empty() ? "" : " and ") + std::string("'") + describe(f) + "'";
                    diags_.error(pos, "'" + n + "' is ambiguous here: this module sees its declarations in " + list +
                                          " — a module may see only one declaration of a name; import it by name from "
                                          "one module only");
                }
            }
            const Decl* own = best(file_);
            return (own ? own : best(seen.front()->file))->key;
        }
        if (!seen.empty()) return best(seen.front()->file)->key;
        if (invisibleOk && firstAny) return firstAny->key;
        return std::nullopt;
    }

    void type(TypeRef& t) {
        if (t.kind == TypeRef::Kind::Named && !t.name.empty() && !generic(t.name) && !builtin(t.name))
            if (auto k = pick(t.name, t.pos, {Space::Type, Space::Case}, true)) t.name = *k;
        for (auto& a : t.args) type(a);
        for (auto& r : t.ret) type(r);
    }
    void attrs(std::vector<AttrUse>& as) {
        for (auto& a : as) {
            if (auto k = pick(a.name, a.pos, {Space::Type}, true)) a.name = *k;
            for (auto& g : a.args) expr(g.value);
        }
    }
    void params(std::vector<Param>& ps) { // declared in the current frame, each after its own type and default
        for (auto& p : ps) {
            type(p.type);
            attrs(p.attributes);
            expr(p.defaultValue);
            declare(p.name);
        }
    }

    // A name in value position (sema's checkName): a local, then a module value or union case. A type there is left
    // bare — sema tries the enclosing class's statics and the functions first, and asks keyOf for its message.
    void valueName(Expr& e) {
        if (local(e.text)) return;
        if (auto k = pick(e.text, e.pos, {Space::Value, Space::Case}, !fnNames_.count(e.text))) e.text = *k;
    }
    // A callee name (sema's checkCall): a local, then a type or union case, then a function, then a module value.
    void calleeName(Expr& e) {
        if (local(e.text)) return;
        const bool fn = fnNames_.count(e.text) != 0;
        if (auto k = pick(e.text, e.pos, {Space::Type, Space::Case}, !fn)) { e.text = *k; return; }
        if (fn) return;
        if (auto k = pick(e.text, e.pos, {Space::Value}, true)) e.text = *k;
    }
    // The left side of `X.m` (sema's checkMember): an enum or another type first — even over a local — else a value.
    void memberLhs(Expr& e) {
        if (auto k = pick(e.text, e.pos, {Space::Type}, !local(e.text) && !fnNames_.count(e.text))) { e.text = *k; return; }
        valueName(e);
    }

    // P43 #95 (D7): `Shape.Circle` / `Shape.Circle(r)` — once the left side resolved to a union, the member is that
    // union's case: the Member becomes a Name holding the case's key (the union kept in `caseQualifier`), so a case
    // two visible unions share is reachable without ambiguity, and sema and lowering see a plain case.
    bool qualifiedCase(Expr& e) {
        auto cs = casesOf_.find(e.lhs->text);
        if (cs == casesOf_.end()) return false;
        for (const auto& [name, key] : cs->second)
            if (name == e.text) {
                e.caseQualifier = e.lhs->text;
                e.caseQualifierPos = e.lhs->pos;
                e.kind = ExprKind::Name; // `pos` stays at the case name
                e.text = key;
                e.lhs = nullptr;
                e.flag = false;
                return true;
            }
        return false;
    }

    void pattern(Pattern& p) {
        switch (p.kind) {
            case PatKind::Binding:
                if (p.hasType) type(p.type);
                declare(p.name);
                break;
            case PatKind::Ctor:
                if (!p.qualifier.empty()) {
                    // A qualified case: the qualifier is a type (sema checks it is the matched one); a union's
                    // case takes that union's case key, an enum's stays bare (enum cases are not keyed).
                    if (auto q = pick(p.qualifier, p.qualifierPos, {Space::Type}, true)) p.qualifier = *q;
                    if (auto cs = casesOf_.find(p.qualifier); cs != casesOf_.end())
                        for (const auto& [name, key] : cs->second)
                            if (name == p.name) {
                                p.name = key;
                                break;
                            }
                } else if (auto k = pick(p.name, p.pos, {Space::Case}, true)) {
                    p.name = *k;
                }
                for (auto& s : p.sub) pattern(s);
                break;
            case PatKind::Tuple:
                for (auto& s : p.sub) pattern(s);
                break;
            case PatKind::Literal:
                expr(p.literal);
                break;
            default: break;
        }
    }

    void expr(ExprPtr& p) {
        if (p) expr(*p);
    }
    void expr(Expr& e) {
        type(e.type); // a lambda body's annotated result type rides on the body expression
        for (auto& ta : e.typeArgs) type(ta);
        if (e.kind == ExprKind::Cast || e.kind == ExprKind::Is || e.kind == ExprKind::As) type(e.castType);
        switch (e.kind) {
            case ExprKind::Name: valueName(e); return;
            case ExprKind::Call:
                if (e.lhs && e.lhs->kind == ExprKind::Name) {
                    type(e.lhs->type);
                    calleeName(*e.lhs);
                } else {
                    expr(e.lhs);
                }
                expr(e.rhs);
                expr(e.extra);
                for (auto& a : e.args) expr(a);
                for (auto& f : e.fields) expr(f.value);
                return;
            case ExprKind::Member:
                if (e.lhs && e.lhs->kind == ExprKind::Name) {
                    type(e.lhs->type);
                    memberLhs(*e.lhs);
                    if (qualifiedCase(e)) return;
                } else {
                    expr(e.lhs);
                }
                for (auto& a : e.args) expr(a);
                return;
            case ExprKind::Lambda:
                push();
                params(e.params);
                expr(e.lhs);
                for (auto& s : e.block) stmt(s);
                pop();
                return;
            case ExprKind::Match:
                expr(e.lhs);
                for (auto& arm : e.arms) {
                    push();
                    pattern(arm.pattern);
                    expr(arm.guard);
                    expr(arm.body);
                    block(arm.block);
                    pop();
                }
                return;
            case ExprKind::Is:
                expr(e.lhs);
                declare(e.text); // on an `if` condition's `&&` spine: the `if` scope (sema refuses it elsewhere)
                return;
            default: break;
        }
        expr(e.lhs);
        expr(e.rhs);
        expr(e.extra);
        for (auto& a : e.args) expr(a);
        for (auto& f : e.fields) expr(f.value);
        block(e.block);
    }

    void stmt(StmtPtr& p) {
        if (p) stmt(*p);
    }
    void stmts(std::vector<StmtPtr>& ss) {
        for (auto& s : ss) stmt(s);
    }
    void block(std::vector<StmtPtr>& ss) {
        if (ss.empty()) return;
        push();
        stmts(ss);
        pop();
    }
    void stmt(Stmt& s) {
        if (s.hasDeclType) type(s.declType);
        switch (s.kind) {
            case StmtKind::Let:
                expr(s.value);
                if (s.tupleNames.empty()) declare(s.name);
                for (const auto& n : s.tupleNames) declare(n);
                break;
            case StmtKind::If:
                push(); // the condition's `is` bindings and the then-branch share one scope (sema)
                expr(s.value);
                stmts(s.thenBody);
                pop();
                block(s.elseBody);
                break;
            case StmtKind::While:
                expr(s.value);
                block(s.thenBody);
                break;
            case StmtKind::For:
                expr(s.value);
                push();
                pattern(s.forBinding);
                stmts(s.thenBody);
                pop();
                break;
            case StmtKind::Use:
                expr(s.value);
                push();
                declare(s.name);
                stmts(s.thenBody);
                pop();
                break;
            case StmtKind::Try:
                block(s.thenBody);
                for (auto& c : s.catches) {
                    push();
                    type(c.type);
                    declare(c.name);
                    expr(c.guard);
                    stmts(c.body);
                    pop();
                }
                block(s.finallyBody);
                break;
            default: // Assign, ExprStmt, Return, Throw, Yield, Break, Continue
                expr(s.target);
                expr(s.value);
                break;
        }
    }

    void members(std::vector<Member>& ms) {
        for (auto& m : ms) {
            pushGenerics(m.generics);
            type(m.type);
            type(m.returnType);
            attrs(m.attributes);
            push();
            params(m.params);
            expr(m.init);
            stmts(m.body);
            expr(m.exprBody);
            pop();
            if (m.hasSetter) {
                push();
                declare(m.setterParam);
                stmts(m.setterBody);
                pop();
            }
            generics_.pop_back();
        }
    }
    bool enter(int fid) {
        if (!isUser(fid)) return false;
        file_ = fid;
        frames_.clear();
        generics_.clear();
        return true;
    }
    void walkAll() {
        for (auto& d : unit_.functions) {
            if (!enter(d.pos.fileId)) continue;
            pushGenerics(d.generics);
            push();
            params(d.params);
            type(d.returnType);
            attrs(d.attributes);
            stmts(d.body);
            pop();
        }
        for (auto& d : unit_.extensions) {
            if (!enter(d.pos.fileId)) continue;
            pushGenerics(d.generics);
            type(d.receiver);
            push();
            params(d.params);
            type(d.returnType);
            stmts(d.body);
            expr(d.exprBody);
            pop();
        }
        for (auto& d : unit_.values) {
            if (!enter(d.pos.fileId)) continue;
            if (d.hasType) type(d.type);
            push();
            expr(d.init);
            pop();
        }
        for (auto& d : unit_.records) {
            if (!enter(d.pos.fileId)) continue;
            pushGenerics(d.generics);
            push();
            params(d.fields);
            pop();
            for (auto& b : d.bases) type(b);
            attrs(d.attributes);
            members(d.members);
        }
        for (auto& d : unit_.classes) {
            if (!enter(d.pos.fileId)) continue;
            pushGenerics(d.generics);
            for (auto& b : d.bases) type(b);
            attrs(d.attributes);
            members(d.members);
        }
        for (auto& d : unit_.interfaces) {
            if (!enter(d.pos.fileId)) continue;
            pushGenerics(d.generics);
            for (auto& b : d.bases) type(b);
            members(d.members);
        }
        for (auto& d : unit_.unions) {
            if (!enter(d.pos.fileId)) continue;
            pushGenerics(d.generics);
            for (auto& c : d.cases) {
                push();
                params(c.params);
                pop();
            }
        }
        for (auto& d : unit_.externAttrs) {
            if (!enter(d.pos.fileId)) continue;
            push();
            params(d.params);
            pop();
        }
    }
};

// The embedded source of a first-party module by logical name (for the language server to serve std
// definitions as read-only virtual documents). Empty when the name isn't a known embedded module.
std::string embeddedModuleSource(const std::string& name) {
    if (name == kCoreModuleName || name == "core") return STD_CORE;
    if (const char* src = stdModuleSource(name)) return src;
    return std::string();
}

// Link the core prelude + imported + lib modules into a parsed `unit`, then type-check it — the shared
// front end behind both `compile()` (which then lowers/emits) and `analyze()` (which returns the checked
// AST for tooling). Bails between passes on the first error. `model`/`req` are forwarded to `check` so the
// LSP path can request a semantic model; `compile` passes nullptr and pays nothing.
// P43 D16 (slice 14): every module's imports (std ones included, and what std modules import in turn), and the
// modules every module sees without an import (the lib prelude, std.core). A module's downward closure is what its
// output may depend on (PLAN slice 14, rule R1).
struct ModuleEdges {
    std::map<std::string, std::set<std::string>> edges; // importer canon ("" = the entry) -> imported canons
    std::set<std::string> ambient;
    // `from` and everything it reaches through imports, plus the ambient modules and theirs.
    std::set<std::string> closureOf(const std::string& from) const {
        std::set<std::string> seen;
        std::vector<std::string> work{from};
        for (const auto& a : ambient) work.push_back(a);
        while (!work.empty()) {
            const std::string c = std::move(work.back());
            work.pop_back();
            if (!seen.insert(c).second) continue;
            if (auto it = edges.find(c); it != edges.end())
                for (const auto& n : it->second) work.push_back(n);
        }
        return seen;
    }
};

// P47 D8: removes every body of a library's files in which the checker ignored an error. That code has no complete types, and
// it is not generated here, so lowering must not see it.
static void dropBodies(CompilationUnit& unit, const std::set<int>& files) {
    if (files.empty()) return;
    for (auto& f : unit.functions)
        if (files.count(f.pos.fileId)) f.body.clear();
    for (auto& e : unit.extensions)
        if (files.count(e.pos.fileId) && (e.exprBody || !e.body.empty())) { // it keeps a body: without one it has no implementation
            auto nothing = std::make_unique<Stmt>();
            nothing->kind = StmtKind::Return;
            nothing->pos = e.pos;
            e.exprBody.reset();
            e.body.clear();
            e.body.push_back(std::move(nothing));
        }
    const auto members = [&](auto& decls) {
        for (auto& d : decls)
            if (files.count(d.pos.fileId))
                for (auto& m : d.members) {
                    m.body.clear();
                    m.setterBody.clear();
                    m.exprBody.reset();
                    m.exprBodied = false;
                    m.init.reset();
                }
    };
    members(unit.records);
    members(unit.classes);
}

bool runFrontEnd(CompilationUnit& unit, ModuleResolver* resolver, const LibConfig& lib, DiagnosticBag& diags,
                 SemanticModel* model, const SemanticRequest* req, SourceMap* src, ImportGraph* graph = nullptr,
                 std::set<std::string>* importedStd = nullptr, ModuleEdges* edgesOut = nullptr,
                 bool syntheticEntry = false, const std::string& target = {}) {
    ScopeRec scope;
    scope.userModules.insert(""); // the entry
    std::set<std::string> ambient;
    std::map<std::string, std::set<std::string>> libEdges;
    int coreFile = 0;
    {
        PhaseTimer timer("link"); // P43 S1
        coreFile = linkCoreModule(unit, diags, src); if (diags.hasErrors()) return false; // Error/Iterable (no import)
        linkModules(unit, resolver, diags, src, graph, &scope); if (diags.hasErrors()) return false; // imported std + user modules
        // P43 D14(c) (slice 14): compileMany's entry only links the roots — it is no module: it sees nothing, so it never
        // makes two roots' declarations "seen together" (D15), and no import edge leaves it.
        if (syntheticEntry) {
            scope.userModules.erase("");
            scope.edges.erase("");
            if (graph) graph->erase("");
        }
        // P43 D16 (slice 14b, R3): the core types are in scope in EVERY module, so a user module redeclaring one is
        // refused like the entry is (linkCoreModule) — not only when it happens to be the file the build started at.
        {
            std::set<std::string> core;
            for (const auto& c : unit.classes) if (c.pos.fileId == coreFile) core.insert(c.name);
            for (const auto& u : unit.unions) if (u.pos.fileId == coreFile) core.insert(u.name);
            auto refuse = [&](const std::string& origin, const std::string& name, const SourcePos& at) {
                if (origin.empty() || origin == kPreludeOrigin || !core.count(name)) return;
                diags.error(at, "'" + name + "' redeclares the std core type '" + name + "' — the core types are "
                                "always in scope (std code relies on them); rename it");
            };
            for (const auto& c : unit.classes) refuse(c.originModule, c.name, c.namePos.line ? c.namePos : c.pos);
            for (const auto& u : unit.unions) refuse(u.originModule, u.name, u.pos);
            for (const auto& r : unit.records) refuse(r.originModule, r.name, r.namePos.line ? r.namePos : r.pos);
            for (const auto& i : unit.interfaces) refuse(i.originModule, i.name, i.namePos.line ? i.namePos : i.pos);
            for (const auto& e : unit.enums) refuse(e.originModule, e.name, e.pos);
            if (diags.hasErrors()) return false;
        }
        linkLibModules(unit, lib, resolver, diags, src, &ambient, &libEdges); if (diags.hasErrors()) return false; // ambient prelude (not recorded)
        // P42 D8: the `Meta.members` desugaring constructs std.meta's classes, imported or not.
        // P43 D16 (slice 14): the modules that call it import std.meta, in effect (ModuleEdges).
        const std::set<std::string> metaUsers = MetaTableScan{}.users(unit);
        if (!scope.fileOf.count("std.meta") && !metaUsers.empty()) {
            linkImplicitStd(unit, "std.meta", resolver, diags, src, &libEdges);
            if (diags.hasErrors()) return false;
        }
        if (edgesOut) {
            for (const auto& [importer, imps] : scope.edges)
                for (const auto& imp : imps) edgesOut->edges[importer].insert(imp.canon);
            for (const auto& [importer, imps] : libEdges) edgesOut->edges[importer].insert(imps.begin(), imps.end());
            for (const auto& u : metaUsers) edgesOut->edges[u].insert("std.meta");
            edgesOut->ambient = ambient;
            edgesOut->ambient.insert(kCoreModuleName);
        }
    }
    if (importedStd) { // P42: what the USER side asks for — a module only another std module imports is not in it
        for (const auto& [importer, imports] : scope.edges)
            if (scope.userModules.count(importer))
                for (const auto& imp : imports)
                    if (imp.canon.rfind("std.", 0) == 0) importedStd->insert(imp.canon);
        for (const auto& a : ambient)
            if (a.rfind("std.", 0) == 0) importedStd->insert(a);
    }
    // P43 D15: module-scoped names — every user declaration and reference takes its declaration key (ModuleNamer).
    // A D15 error does not stop here: every name still gets a key (an ambiguous one its module's own, else the first),
    // so sema runs and the language server keeps its model while the user fixes the clash.
    std::optional<ModuleNamer> namer;
    if (src) {
        PhaseTimer timer("names");
        namer.emplace(unit, scope, graph, coreFile, ambient, *src, diags);
        namer->run();
    }
    // P40 review A8: sema resolves overloads against the calling module's D16 view (needs the file ids).
    ModuleVisibility vis;
    std::map<int, std::string> canonOf;
    if (src) {
        canonOf = canonsOf(*src);
        vis.visible = [&](int fromFile, int declFile, const std::string& name) {
            std::string why;
            return scopeVisible(scope, coreFile, ambient, canonOf, fromFile, declFile, name, why);
        };
        vis.keyOf = [&](int fromFile, const std::string& name, bool types) { return namer->keyOf(fromFile, name, types); };
        vis.seenTogether = [&](int fileA, int fileB, const std::string& name) {
            for (const auto& [fid, canon] : canonOf) {
                if (!scope.userModules.count(canon)) continue;
                std::string why;
                if (scopeVisible(scope, coreFile, ambient, canonOf, fid, fileA, name, why) &&
                    scopeVisible(scope, coreFile, ambient, canonOf, fid, fileB, name, why))
                    return true;
            }
            return false;
        };
        vis.describe = [&](int fileId) {
            auto c = canonOf.find(fileId);
            if (fileId >= 1 && fileId < static_cast<int>(src->files.size()) && !src->files[fileId].empty())
                return src->files[fileId]; // the entry is stored under its path, a module under its canon
            return c == canonOf.end() ? std::string("?") : c->second;
        };
    }
    {
        PhaseTimer timer("sema"); // P43 S1
        if (src && lib.externalModule) { // P47 D8
            auto known = std::make_shared<std::map<int, bool>>();
            diags.setForeignFiles([src, known, &lib, &target](int fid) {
                auto [at, isNew] = known->emplace(fid, false);
                if (isNew && fid > 0 && fid < static_cast<int>(src->files.size())) {
                    const std::optional<ExternalModule> x = lib.externalModule(target, src->files[fid]);
                    at->second = x && !x->generate; // code that is generated here must be right
                }
                return at->second;
            });
        }
        check(unit, diags, model, req, src ? &vis : nullptr);
        diags.setForeignFiles(nullptr);
        dropBodies(unit, diags.filesWithIgnoredErrors());
    }
    // D16: names are visible only to the module that imports them. Needs the per-module file ids (src).
    if (src && !diags.hasErrors()) {
        PhaseTimer timer("scope check"); // P43 S1
        ScopeChecker(unit, scope, coreFile, ambient, *src, diags).run();
    }
    return !diags.hasErrors();
}

BackendHandle findTarget(const std::string& name) {
    BackendHandle h;
    h.name_ = name;
    h.backend_ = findBackend(name);
    if (!h.backend_) {
        std::string known;
        for (const auto& n : backendNames()) { if (!known.empty()) known += ", "; known += n; }
        h.error_ = known.empty()
                       ? "unknown target '" + name + "' (no target plugins are loaded — expected "
                             "plugins/<target>/polyglot-plugin.json next to the executable)"
                       : "unknown target '" + name + "' (known targets: " + known + ")";
    }
    return h;
}

// Attach the ACTIVE target's std overlay arms (from its plugin) onto the linked skeleton decls (P19 slice
// 9b): binding members / `type` / `init` on extern classes, extension fns, and expect fns (a synthesized
// single-`extern` actual). Runs AFTER sema (templates are opaque — nothing to re-check) and BEFORE the
// capability gate, so a used member with no overlay entry refuses exactly like a missing `actual` arm.
// A decl that already carries an arm for this target keeps it (user/source arms win).
void injectStdOverlays(CompilationUnit& unit, const Backend& backend) {
    const auto& ov = backend.stdOverlays();
    if (ov.empty()) return;
    const std::string target = backend.name();
    auto find = [&](const std::string& key) -> const StdBinding* {
        auto it = ov.find(key);
        return it == ov.end() ? nullptr : &it->second;
    };
    auto hasArm = [&](const std::vector<TargetBinding>& bs) {
        for (const auto& b : bs)
            if (b.target == target) return true;
        return false;
    };
    for (auto& c : unit.classes) {
        if (!c.isExtern) continue;
        if (const StdBinding* t = find(c.name + ".type"); t && !hasArm(c.typeBindings))
            c.typeBindings.push_back({target, t->tmpl, c.pos, t->preludeKeys});
        for (auto& mem : c.members) {
            const std::string key = c.name + "." + (mem.kind == MemberKind::Constructor ? "constructor" : mem.name);
            if (const StdBinding* t = find(key); t && !hasArm(mem.bindings))
                mem.bindings.push_back({target, t->tmpl, mem.pos, t->preludeKeys, t->simpleTmpl});
        }
    }
    for (auto& e : unit.extensions)
        if (const StdBinding* t = find(e.receiver.name + "." + e.name); t && !hasArm(e.bindings))
            e.bindings.push_back({target, t->tmpl, e.pos, t->preludeKeys, t->simpleTmpl});
    // Expect fns: synthesize the actual — the signature cloned, the body a single opaque extern (every
    // first-party actual was exactly that shape; richer bodies stay expressible as source arms).
    std::vector<FunctionDecl> synthesized;
    for (const auto& f : unit.functions) {
        if (!f.isExpect) continue;
        bool have = false;
        for (const auto& g : unit.functions)
            if (!g.isExpect && g.name == f.name && g.actualTarget == target) have = true;
        if (have) continue;
        const StdBinding* t = find(f.name);
        if (!t) continue;
        FunctionDecl a;
        a.name = f.name;
        a.mangledName = f.mangledName;
        a.linkName = f.linkName;
        a.pos = f.pos;
        a.namePos = f.namePos;
        a.generics = f.generics;
        for (const auto& p : f.params) { // Param owns its default expr — clone the declared shape only
            Param cp;                    // (no std expect declares a default; source arms cover that case)
            cp.name = p.name;
            cp.type = p.type;
            a.params.push_back(std::move(cp));
        }
        a.returnType = f.returnType;
        a.isAsync = f.isAsync;
        a.actualTarget = target;
        a.originModule = f.originModule; // §4.5: the synthesized actual inherits the expect fn's origin (prelude)
        auto ex = std::make_unique<Expr>();
        ex->kind = ExprKind::Extern;
        ex->pos = f.pos;
        ex->text = t->tmpl;
        ex->preludeKeys = t->preludeKeys; // P40 §0: the actual's helper requirements ride on its extern
        auto st = std::make_unique<Stmt>();
        st->pos = f.pos;
        const bool returnsUnit = a.returnType.kind == TypeRef::Kind::Named && a.returnType.name == "unit";
        st->kind = returnsUnit ? StmtKind::ExprStmt : StmtKind::Return;
        st->value = std::move(ex);
        a.body.push_back(std::move(st));
        synthesized.push_back(std::move(a));
    }
    for (auto& f : synthesized) unit.functions.push_back(std::move(f));
}

// §4.5: the emitted basename for an imported user module — its canonical path's last path component with a
// trailing `.pg` stripped (pure string arithmetic; Core does no filesystem IO). v1 output is flat.
static std::string moduleBasename(const std::string& canon) {
    std::size_t slash = canon.find_last_of("/\\");
    std::string f = (slash == std::string::npos) ? canon : canon.substr(slash + 1);
    if (f.size() > 3 && f.compare(f.size() - 3, 3, ".pg") == 0) f.resize(f.size() - 3);
    return f;
}

// ---- P47 D19 (issue #129): the shared std package holds the std TYPES, and nothing else that anyone may use ----
// Two libraries must agree on a type that passes between them (`Set`, `Option`); a function they can each have a copy of.
// So everything but the types stays ours to change, and the package's public surface is as small as it can be.

template <class M, class F> void forEachTypeList(M& m, F f) {
    f(m.enums); f(m.unions); f(m.records); f(m.classes); f(m.interfaces);
}
// The std module (std.core included) that declares a still-prelude declaration; "" = none (a third-party `lib`).
template <class D> std::string stdModuleOf(const D& d, const SourceMap& sources) {
    if (!ir::isPreludeOrigin(d.originModule)) return {};
    const std::string& file = sources.canon(d.pos.fileId);
    return file == kCoreModuleName || isStdModuleName(file) ? file : std::string();
}
// The origin of a std module's types in a project that takes them from the package; the module's functions keep its name.
constexpr const char* kStdTypesSuffix = "#types";

// A project that uses the package: its std types get an origin of their own, which the host maps to the package. Returns
// each such origin -> its std module. Where every file has its own core prelude, the core types stay in it.
static std::map<std::string, std::string> moveStdTypesToPackage(ir::Module& m, const SourceMap& sources, bool corePerFile) {
    std::map<std::string, std::string> moved;
    forEachTypeList(m, [&](auto& decls) {
        for (auto& d : decls) {
            const std::string mod = stdModuleOf(d, sources);
            if (mod.empty() || (corePerFile && mod == kCoreModuleName)) continue;
            d.originModule = mod + kStdTypesSuffix;
            moved.emplace(d.originModule, mod);
        }
    });
    return moved;
}

// The package itself: every std type, and of the functions and values only what the types' own code reaches. Returns the
// names it keeps.
static std::set<std::string> keepStdTypesOnly(ir::Module& m, const SourceMap& sources) {
    std::set<std::string> types;
    forEachTypeList(m, [&](const auto& decls) {
        for (const auto& d : decls) if (!stdModuleOf(d, sources).empty()) types.insert(d.name);
    });
    std::set<std::string> kept = preludeReach(m, &types);
    kept.insert(types.begin(), types.end());
    auto drop = [&](auto& decls, auto reached) {
        decls.erase(std::remove_if(decls.begin(), decls.end(), [&](const auto& d) {
            const std::string mod = stdModuleOf(d, sources);
            return !mod.empty() && mod != kCoreModuleName && !reached(d);
        }), decls.end());
    };
    const auto fn = [&](const ir::Function& d) {
        return kept.count(d.name) != 0 || (!d.mangledName.empty() && kept.count(d.mangledName) != 0);
    };
    drop(m.functions, fn);
    drop(m.extensions, fn);
    drop(m.globals, [&](const ir::Global& d) { return kept.count(d.name) != 0; });
    return kept;
}

// A std module and the std modules it imports, directly or not. A std file may name only their types: its text must not
// depend on what the rest of the build uses (P43 D16, rule R1).
static std::set<std::string> stdModuleClosure(const std::string& module) {
    std::set<std::string> seen;
    std::vector<std::string> todo{module};
    while (!todo.empty()) {
        const std::string m = todo.back();
        todo.pop_back();
        const char* source = stdModuleSource(m);
        if (!seen.insert(m).second || !source) continue;
        std::istringstream lines{std::string(source)};
        for (std::string line; std::getline(lines, line);) {
            if (line.rfind("import ", 0) != 0) continue;
            const std::size_t from = line.find("\"std.");
            const std::size_t to = from == std::string::npos ? from : line.find('"', from + 1);
            if (to != std::string::npos) todo.push_back(line.substr(from + 1, to - from - 1));
        }
    }
    return seen;
}

// P42 D21: on a per-file-prelude target, give every non-core std module's LOWERED declarations their module's
// logical name as origin instead of the prelude sentinel, so the partitioned emit writes the module once as its
// own shared file (`__polyglot_std_<module>`) and the files using it import it, instead of each file carrying a
// copy. Sema and lowering ran with these declarations still prelude (the `_pg_` guard naming depends on it);
// only emission partitions differently. Every std module is lexed under its own fileId, so a declaration's
// module is its source file. Returns the modules that now have declarations of their own.
//
// WHICH modules get a file (P42 slice 2): a module a user module (or the lib config) imports, and every module
// whose declarations the emitted code reaches — user code, or the whole of a module that has a file. A module
// linked only because another std module imports one of its types (std.io names std.binary's `Bytes`) and
// reached by nothing stays prelude: its declarations are pruned like any unreached prelude, so a program that
// reads text files carries no `BinaryReader`. Reach is computed on the whole closure, so a module's existence
// depends on what the root uses or imports, never its bytes.
static std::set<std::string> moveStdModulesOutOfPrelude(ir::Module& m, const SourceMap& sources,
                                                        const std::set<std::string>& imported,
                                                        const std::function<bool(const std::string&)>& emitted) {
    auto moduleOf = [&](const auto& d) -> std::string {
        if (!ir::isPreludeOrigin(d.originModule)) return std::string();
        const std::string& file = sources.canon(d.pos.fileId);
        return isStdModuleName(file) ? file : std::string(); // std.core, a third-party lib, no position: none
    };
    // Every name a reference can use for a std module's declaration -> the modules declaring it (a function name
    // may repeat across modules; a name in two modules keeps both, which can only add a file, never drop one).
    std::map<std::string, std::set<std::string>> owners;
    auto own = [&](const auto& decls) {
        for (const auto& d : decls)
            if (const std::string mod = moduleOf(d); !mod.empty()) owners[d.name].insert(mod);
    };
    auto ownFns = [&](const std::vector<ir::Function>& decls) {
        for (const auto& d : decls) {
            const std::string mod = moduleOf(d);
            if (mod.empty()) continue;
            owners[d.name].insert(mod);
            if (!d.mangledName.empty()) owners[d.mangledName].insert(mod);
        }
    };
    own(m.enums); own(m.unions); own(m.records); own(m.classes); own(m.interfaces); own(m.globals);
    ownFns(m.functions); ownFns(m.extensions);
    std::set<std::string> filed;
    for (const auto& mod : imported)
        if (isStdModuleName(mod)) filed.insert(mod);
    for (;;) { // fixpoint: a module that gets a file is emitted whole, so its declarations are roots too
        std::set<std::string> forced;
        for (const auto& [name, mods] : owners)
            for (const auto& mod : mods)
                if (filed.count(mod)) forced.insert(name);
        const std::size_t before = filed.size();
        for (const auto& name : preludeReachOf(m, emitted, &forced))
            if (auto it = owners.find(name); it != owners.end()) filed.insert(it->second.begin(), it->second.end());
        if (filed.size() == before) break;
    }
    std::set<std::string> moved;
    auto rehome = [&](auto& decls) {
        for (auto& d : decls) {
            const std::string mod = moduleOf(d);
            if (mod.empty() || !filed.count(mod)) continue;
            d.originModule = mod;
            moved.insert(mod);
        }
    };
    rehome(m.enums);
    rehome(m.unions);
    rehome(m.records);
    rehome(m.classes);
    rehome(m.interfaces);
    rehome(m.globals);
    rehome(m.extensions);
    rehome(m.functions);
    return moved;
}

// P30 slice 8: the relative import specifier from one emitted file's directory to another's — pure
// lexical arithmetic over the host-provided (already normalized, '/'-separated) dir keys; Core does
// no filesystem IO. Same dir → "./<base>" (the historical flat shape, byte-identical); a specifier
// that doesn't climb gets a "./" prefix (a bare "sub/mod" would read as a package import in ESM).
// P43 D13: spelled in the target's `relativeImports.style` — "esm" as above, "slash" without the `./` (PHP
// `__DIR__ . '/<path>'`), "dotted" package-relative (Python: `.util`, `.sub.util`, `..io.reader`; one dot per level
// climbed plus one). `folders` receives the folder names the specifier descends into (the names a dotted import spells).
struct RelSpec {
    std::string path;
    std::string package; // the folder part: dotted `..io`, slash/esm `../io` ("" = the importing file's folder)
    std::vector<std::string> folders;
};
static RelSpec relativeSpecifier(const std::string& fromDir, const std::string& toDir, const std::string& base,
                                 const std::string& style) {
    auto split = [](const std::string& s) {
        std::vector<std::string> v;
        std::size_t b = 0;
        while (b <= s.size()) {
            std::size_t e = s.find('/', b);
            if (e == std::string::npos) e = s.size();
            if (e > b) v.push_back(s.substr(b, e - b));
            b = e + 1;
        }
        return v;
    };
    const auto f = split(fromDir), t = split(toDir);
    std::size_t i = 0;
    while (i < f.size() && i < t.size() && f[i] == t[i]) ++i;
    RelSpec out;
    out.folders.assign(t.begin() + static_cast<std::ptrdiff_t>(i), t.end());
    const std::size_t ups = f.size() - i;
    if (style == "dotted") {
        out.package = std::string(ups + 1, '.');
        for (std::size_t k = 0; k < out.folders.size(); ++k) out.package += (k ? "." : "") + out.folders[k];
        out.path = out.package + (out.folders.empty() ? "" : ".") + base;
        return out;
    }
    std::string rel;
    for (std::size_t k = 0; k < ups; ++k) rel += "../";
    for (const auto& d : out.folders) rel += d + "/";
    if (style == "esm" && rel.rfind("../", 0) != 0) rel = "./" + rel; // same folder: "./<base>", byte-identical
    out.package = rel.empty() ? rel : rel.substr(0, rel.size() - 1);
    out.path = rel + base;
    return out;
}

// §4.5: the cross-module import list a given file emits. C# needs none (global-namespace types + `partial`
// wrappers in one assembly). Other targets get one entry per user import, keyed to the imported module's
// emitted basename; the selective group is pre-joined ("a, b as c") since TS and Python share that spelling.
// For a `crossDirImports` target (P30 slice 8) `mi.path` is the FULL relative specifier, computed from the
// host's routed output dirs (no router = flat = "./<base>"); otherwise it stays the bare basename.
static std::vector<ir::ModuleImport> buildImports(const ImportGraph& graph, const std::string& fileOrigin,
                                                  const std::map<std::string, std::string>& baseByCanon,
                                                  bool linksWithoutImports, bool crossDir,
                                                  const std::function<std::string(const std::string&)>& outDirOf,
                                                  const std::map<std::string, std::string>& allNamesByCanon,
                                                  const std::map<std::string, std::map<std::string, std::vector<std::string>>>& fnNamesByCanon,
                                                  const std::map<std::string, std::set<std::string>>& spelledRefs,
                                                  const std::map<std::string, std::map<std::string, char>>& unboundByCanon,
                                                  const std::map<std::string, std::set<std::string>>& emittedByCanon,
                                                  const std::map<std::string, ExternalModule>& externals,
                                                  const RelativeImports& rel,
                                                  std::vector<std::pair<std::string, std::string>>& problems) {
    std::vector<ir::ModuleImport> out;
    // Review r7: a name the target emits with no runtime binding — importing it as a value is a run-time failure
    // (Node: "does not provide an export named", Python ImportError) although tsc accepts it. A type-only one
    // (manifest `typeOnlyImports`: a TS union or interface) moves out of `names`/`allNames` into `typeNames`; one
    // with no export under that name at all (`unboundImports`: a union case, a Python union) is dropped.
    // P47 D1 (#131): so is every name the module does not emit on this target (an extern class, a bound extension, an
    // `expect fn` with no actual here, an attribute no Meta query reads (#102)).
    auto splitTypeOnly = [&](ir::ModuleImport& mi, const std::string& canon) {
        if (mi.isNamespace) return;
        static const std::map<std::string, char> kAllBound;
        static const std::set<std::string> kNothing;
        const auto t = unboundByCanon.find(canon);
        const std::map<std::string, char>& unbound = t == unboundByCanon.end() ? kAllBound : t->second;
        const auto e = emittedByCanon.find(canon);
        const std::set<std::string>& emitted = e == emittedByCanon.end() ? kNothing : e->second;
        auto split = [&](std::string& list) {
            std::string keep;
            for (std::size_t p = 0; p < list.size();) {
                const std::size_t q = list.find(", ", p);
                const std::string item = list.substr(p, q == std::string::npos ? std::string::npos : q - p);
                const std::string name = item.substr(0, item.find(" as "));
                const auto how = unbound.find(name);
                // the entry (canon "") has no list of its own: only a module that is imported is checked
                const bool exists = canon.empty() || emitted.count(declkey::strip(name)) != 0;
                if (exists && (how == unbound.end() || how->second == 't')) {
                    std::string& dst = how == unbound.end() ? keep : mi.typeNames;
                    if (!dst.empty()) dst += ", ";
                    dst += item;
                }
                if (q == std::string::npos) break;
                p = q + 2;
            }
            list = keep;
        };
        split(mi.names);
        split(mi.allNames);
    };
    if (linksWithoutImports) return out; // modules link by compilation into one unit (plugin trait flag)
    static const std::vector<ResolvedImport> kNone;
    auto it = graph.find(fileOrigin);
    const std::vector<ResolvedImport>& edges = it == graph.end() ? kNone : it->second;
    const std::string fromDir = (crossDir && outDirOf) ? outDirOf(fileOrigin) : std::string();
    // P43 D13 (S4): on a dotted target each name INSIDE the specifier — a folder it descends into, the module's own
    // name — is part of an import statement, so it must be an identifier of the target and no reserved word (`from
    // .my-dir.x import f` is a syntax error). Refused, naming the module, the importer and the name.
    auto checkDotted = [&](const std::string& canon, const RelSpec& r, const std::string& base) {
        if (rel.style != "dotted") return;
        std::vector<std::string> names = r.folders;
        names.push_back(base);
        for (const auto& n : names) {
            const bool reserved = std::find(rel.reserved.begin(), rel.reserved.end(), n) != rel.reserved.end();
            if (isTargetIdentifier(n, rel.identifierCharacters) && !reserved) continue;
            problems.push_back({canon, "the import of '" + canon + "' from " +
                                           (fileOrigin.empty() ? std::string("the entry") : "'" + fileOrigin + "'") +
                                           " is spelled '" + r.path + "', and '" + n + "' " +
                                           (reserved ? "is a reserved word" : "is not an identifier") +
                                           " in an import there: rename the " +
                                           (&n == &names.back() ? "file" : "folder")});
            return;
        }
    };
    auto fill = [&](ir::ModuleImport& mi, const std::string& canon, const std::string& base) {
        if (const auto x = externals.find(canon); x != externals.end()) { // P47: `<package>/<module path>`, in the target's style
            const char sep = rel.style == "dotted" ? '.' : '/';
            std::string full = x->second.importRoot + sep;
            for (const char c : x->second.module) full += c == '/' ? sep : c;
            mi.library = true;
            mi.path = full;
            mi.package = full.substr(0, full.rfind(sep));
            mi.module = full.substr(full.rfind(sep) + 1);
            return;
        }
        if (!crossDir) { mi.path = mi.module = base; return; }
        const RelSpec r = relativeSpecifier(fromDir, outDirOf ? outDirOf(canon) : std::string(), base, rel.style);
        checkDotted(canon, r, base);
        mi.path = r.path;
        mi.package = r.package;
        mi.module = base;
    };
    // P40 review r6 #6: what this file's LOWERED code spells from another module but its source never imported
    // (a record or function default filled in at this call site names the default's own types). Per module:
    // the names still missing once the source imports are counted (a bare import already names them all).
    std::map<std::string, std::vector<std::string>> missing;
    for (const auto& [canon, names] : spelledRefs) {
        if (!baseByCanon.count(canon)) continue;
        std::set<std::string> bound;
        bool bare = false;
        const auto overloads = fnNamesByCanon.find(canon);
        for (const auto& ri : edges) {
            if (ri.fromCanon != canon) continue;
            if (ri.names.empty()) bare = true;
            for (const auto& n : ri.names) {
                bound.insert(n.name);
                if (overloads != fnNamesByCanon.end())
                    if (auto o = overloads->second.find(n.name); o != overloads->second.end())
                        bound.insert(o->second.begin(), o->second.end());
            }
        }
        if (bare) continue;
        for (const auto& n : names) if (!bound.count(n)) missing[canon].push_back(n);
    }
    auto appendMissing = [&](ir::ModuleImport& mi, const std::string& canon) {
        auto ms = missing.find(canon);
        if (ms == missing.end()) return;
        for (const auto& n : ms->second) { if (!mi.names.empty()) mi.names += ", "; mi.names += n; }
        missing.erase(ms);
    };
    // P43 #98: several import statements from one module merge into one target import (a name listed twice is
    // listed once; a bare statement makes the merged import bare), so the output has one import per module.
    std::vector<ResolvedImport> merged;
    for (const auto& ri : edges) {
        auto m = std::find_if(merged.begin(), merged.end(), [&](const ResolvedImport& x) {
            return x.fromCanon == ri.fromCanon && !x.isNamespace && !ri.isNamespace;
        });
        if (m == merged.end()) { merged.push_back(ri); continue; }
        if (m->names.empty()) continue; // already bare: every name
        if (ri.names.empty()) { m->names.clear(); continue; }
        for (const auto& n : ri.names)
            if (std::none_of(m->names.begin(), m->names.end(),
                             [&](const ImportName& k) { return k.name == n.name && k.alias == n.alias; }))
                m->names.push_back(n);
    }
    const auto autoloaded = [&](const std::string& canon) { return !rel.libraries && externals.count(canon) != 0; }; // P47
    for (const auto& ri : merged) {
        auto b = baseByCanon.find(ri.fromCanon);
        if (b == baseByCanon.end()) continue; // imported module contributed no emitted decls
        if (autoloaded(ri.fromCanon)) continue;
        ir::ModuleImport mi;
        fill(mi, ri.fromCanon, b->second);
        mi.canon = ri.fromCanon;
        if (ri.isNamespace) { mi.isNamespace = true; mi.ns = ri.nsAlias; }
        else {
            std::string joined;
            const auto overloads = fnNamesByCanon.find(ri.fromCanon);
            for (const auto& n : ri.names) {
                if (!joined.empty()) joined += ", ";
                const std::vector<std::string>* mangled = nullptr;
                if (overloads != fnNamesByCanon.end())
                    if (auto o = overloads->second.find(n.name); o != overloads->second.end()) mangled = &o->second;
                if (mangled && n.alias.empty()) { // each overload under its exported name
                    for (std::size_t k = 0; k < mangled->size(); ++k) { if (k) joined += ", "; joined += (*mangled)[k]; }
                    continue;
                }
                joined += n.alias.empty() ? n.name : (n.name + " as " + n.alias);
            }
            mi.names = joined;
            // P40 B3: a bare `import "./mod"` makes every name of the module visible (D16), so the target
            // import names them all — a side-effect-only import left an extension-only module's functions
            // undefined (Python NameError, TS TS2304).
            if (ri.names.empty())
                if (auto an = allNamesByCanon.find(ri.fromCanon); an != allNamesByCanon.end()) mi.allNames = an->second;
            if (!ri.names.empty()) appendMissing(mi, ri.fromCanon);
            splitTypeOnly(mi, ri.fromCanon);
            // P43 #95: a selective import whose every name has no runtime binding here (`import { Circle }`: a case
            // is built inline on TS and Python) imports nothing — no empty `import {} from` / `from x import` line.
            if (!ri.names.empty() && mi.names.empty() && mi.allNames.empty() && mi.typeNames.empty()) continue;
        }
        out.push_back(std::move(mi));
    }
    // A module the source never imported at all (a transitive dependency's type, through a filled default).
    const auto rest = missing;
    for (const auto& entry : rest) {
        if (autoloaded(entry.first)) continue;
        ir::ModuleImport mi;
        fill(mi, entry.first, baseByCanon.at(entry.first));
        mi.canon = entry.first;
        appendMissing(mi, entry.first);
        splitTypeOnly(mi, entry.first);
        if (mi.names.empty() && mi.typeNames.empty()) continue; // P43 #95: nothing with a binding left
        out.push_back(std::move(mi));
    }
    return out;
}

// P41 D5 (issue #76): a file's Tier-1 attribute import/using lines, DERIVED from the declarations the file holds
// (each declaration and parameter carries the lines its own bindings need — lower.cpp renderAttrLines), deduped
// in first-use order. Never collected over the closure: a file carries exactly what its own declarations use,
// and a missed use site fails loudly in the consumer's compiler rather than adding a silent extra import.
static void deriveAttrImports(ir::Module& m) {
    std::vector<std::string>& out = m.attrImports;
    out.clear();
    auto add = [&](const std::vector<std::string>& lines) {
        for (const auto& l : lines)
            if (std::find(out.begin(), out.end(), l) == out.end()) out.push_back(l);
    };
    auto params = [&](const std::vector<ir::Param>& ps) { for (const auto& p : ps) add(p.attrImports); };
    auto method = [&](const ir::Method& mm) { add(mm.attrImports); params(mm.params); };
    auto function = [&](const ir::Function& f) { add(f.attrImports); params(f.params); };
    for (const auto& d : m.records) { add(d.attrImports); for (const auto& mm : d.methods) method(mm); }
    for (const auto& d : m.classes) {
        add(d.attrImports);
        for (const auto& f : d.fields) add(f.attrImports);
        params(d.initParams);
        for (const auto& mm : d.methods) method(mm);
    }
    for (const auto& d : m.interfaces) for (const auto& mm : d.methods) method(mm);
    for (const auto& d : m.extensions) function(d);
    for (const auto& d : m.functions) function(d);
}

// P41 D13 (issue #76): ONE output file's view of the once-lowered module. The unit is lowered exactly once per
// (compile, target); each emitted file is a slice of that module — the declarations whose `originModule` the
// file keeps. The IR is move-only, and the prelude declarations are shared by every file of a per-file-prelude
// target, so a slice BORROWS its declarations out of the whole module (recording each one's slot) and the
// destructor returns them — the whole module is intact again for the next file. List order is preserved both
// ways, so emission order is unchanged. (`ir::Method::pairedSetter` points into its class's `methods` buffer,
// which a move carries along, so the pointer stays valid across the borrow.)
// P42 R8: the kept declarations are found through `slots` (every origin's slots, computed once per compile), not by
// scanning every list per file — at 800 modules that scan was O(files × declarations). Ascending slots borrow in list
// order, exactly as the scan did; the borrow returns every declaration to its slot, so `slots` stays valid.
class ModuleSlice {
public:
    ModuleSlice(ir::Module& whole, const SlotsByOrigin& slots, const std::set<std::string>& keep) : whole_(whole) {
        std::vector<const OriginSlots*> kept;
        for (const auto& origin : keep)
            if (const auto it = slots.find(origin); it != slots.end()) kept.push_back(&it->second);
        borrow(whole_.enums, module.enums, enums_, kept, &OriginSlots::enums);
        borrow(whole_.unions, module.unions, unions_, kept, &OriginSlots::unions);
        borrow(whole_.records, module.records, records_, kept, &OriginSlots::records);
        borrow(whole_.classes, module.classes, classes_, kept, &OriginSlots::classes);
        borrow(whole_.interfaces, module.interfaces, interfaces_, kept, &OriginSlots::interfaces);
        borrow(whole_.globals, module.globals, globals_, kept, &OriginSlots::globals);
        borrow(whole_.extensions, module.extensions, extensions_, kept, &OriginSlots::extensions);
        borrow(whole_.functions, module.functions, functions_, kept, &OriginSlots::functions);
    }
    ModuleSlice(const ModuleSlice&) = delete;
    ModuleSlice& operator=(const ModuleSlice&) = delete;
    ~ModuleSlice() {
        auto all = [](const auto&) { return true; };
        release(whole_.enums, module.enums, enums_, all);
        release(whole_.unions, module.unions, unions_, all);
        release(whole_.records, module.records, records_, all);
        release(whole_.classes, module.classes, classes_, all);
        release(whole_.interfaces, module.interfaces, interfaces_, all);
        release(whole_.globals, module.globals, globals_, all);
        release(whole_.extensions, module.extensions, extensions_, all);
        release(whole_.functions, module.functions, functions_, all);
    }

    // P40 §0 on the slice: return (now) every prelude declaration this file does not reach — the same predicate
    // as `pruneUnreachablePrelude`, phrased as a give-back so the declarations survive for the next file.
    // `forcedReach` names what is reached ELSEWHERE (a prelude held on behalf of other files).
    void pruneUnreachablePrelude(const std::set<std::string>* forcedReach) {
        const std::set<std::string> reached = preludeReach(module, forcedReach);
        auto dropNamed = [&](const auto& d) { return ir::isPreludeOrigin(d.originModule) && !reached.count(d.name); };
        auto dropFn = [&](const ir::Function& d) {
            return ir::isPreludeOrigin(d.originModule) && !reached.count(d.name) &&
                   (d.mangledName.empty() || !reached.count(d.mangledName));
        };
        release(whole_.enums, module.enums, enums_, dropNamed);
        release(whole_.unions, module.unions, unions_, dropNamed);
        release(whole_.records, module.records, records_, dropNamed);
        release(whole_.classes, module.classes, classes_, dropNamed);
        release(whole_.interfaces, module.interfaces, interfaces_, dropNamed);
        release(whole_.globals, module.globals, globals_, dropNamed);
        release(whole_.extensions, module.extensions, extensions_, dropFn);
        release(whole_.functions, module.functions, functions_, dropFn);
    }

    ir::Module module; // the slice: this file's declarations; the per-file header fields are the caller's to fill

private:
    template <class T>
    static void borrow(std::vector<T>& from, std::vector<T>& to, std::vector<std::size_t>& at,
                       const std::vector<const OriginSlots*>& kept, std::vector<std::size_t> OriginSlots::*list) {
        for (const OriginSlots* s : kept) at.insert(at.end(), (s->*list).begin(), (s->*list).end());
        std::sort(at.begin(), at.end()); // (several kept origins: back into list order)
        to.reserve(at.size());
        for (std::size_t i : at) to.push_back(std::move(from[i]));
    }
    // Return the entries of `to` that satisfy `back` to their recorded slots in `from`; the rest stay, compacted
    // in order (so `at` stays parallel to `to`).
    template <class T, class Pred>
    static void release(std::vector<T>& from, std::vector<T>& to, std::vector<std::size_t>& at, Pred back) {
        std::size_t w = 0;
        for (std::size_t k = 0; k < to.size(); ++k) {
            if (back(to[k])) { from[at[k]] = std::move(to[k]); continue; }
            if (w != k) { to[w] = std::move(to[k]); at[w] = at[k]; }
            ++w;
        }
        to.erase(to.begin() + static_cast<std::ptrdiff_t>(w), to.end());
        at.erase(at.begin() + static_cast<std::ptrdiff_t>(w), at.end());
    }

    ir::Module& whole_;
    std::vector<std::size_t> enums_, unions_, records_, classes_, interfaces_, globals_, extensions_, functions_;
};

// ---- P43 D18: directory = namespace, file = class (a target with a manifest `moduleLayout`: C#, PHP) ----------------
namespace {
struct LayoutInfo {
    const ModuleLayout* spec = nullptr; // null = the target has no module layout
    std::string rootNs;                 // the root namespace option ("" = the global namespace)
    std::string stdNs;                  // the std types' namespace: rootNs, or the shared std package's (P47 D19)
    std::map<int, std::string> nsOf;    // file id -> its namespace, spelled with the target's separator
    std::map<int, std::string> classOf; // file id -> its module class: a declaration key ("" = free functions)
    // Every keyed name a reference may need qualified: the user types, union cases and module classes (a module value
    // is always read through its class, so it never stands alone). A key inside a longer identifier — a composite
    // such as `_pg_Shape__m` — is not one of these, and is only stripped.
    std::set<std::string> qualifiable;
    std::vector<std::string> stdTypes; // the std types the target emits as namespace members (root namespace)
    std::map<std::string, std::string> stdTypeModule; // each of them -> the std module declaring it
    // The std types a file of namespace `here` names by their qualified name (none in the root namespace).
    // P43 D16 (slice 14): only those of the std modules in `closure` — what the file's module imports, directly or
    // through what it imports, and the ambient ones — never another root's std imports. Null = every one.
    std::vector<std::string> stdTypeImportsFor(const std::string& here, const std::set<std::string>* closure) const {
        std::vector<std::string> out;
        if (here == stdNs) return out;
        for (const auto& t : stdTypes) {
            if (closure)
                if (auto mod = stdTypeModule.find(t); mod != stdTypeModule.end() && !closure->count(mod->second)) continue;
            out.push_back(stdNs.empty() ? t : stdNs + spec->separator + t);
        }
        return out;
    }
    std::string nsOfFile(int fid) const {
        auto it = nsOf.find(fid);
        return it == nsOf.end() ? rootNs : it->second;
    }
    std::string classOfFile(int fid) const {
        auto it = classOf.find(fid);
        return it == classOf.end() ? std::string() : it->second;
    }
    // How a file in namespace `here` must spell a declaration of file `fid`: nothing when they share a namespace,
    // else fully qualified from the global namespace (`global::Root.Sub.` / `\Root\Sub\`) — a `using` would let a
    // same-named type of another module of that folder, or of the reader's own folder, win (PRD §3.6).
    std::string prefixFor(int fid, const std::string& here) const {
        const std::string ns = nsOfFile(fid);
        if (ns == here) return {};
        return spec->qualifiedPrefix + (ns.empty() ? std::string() : ns + spec->separator);
    }
};

// `blockdude_solver` -> `BlockdudeSolver`, `io` -> `Io`: each word's first letter uppercased, words split on `_`/`-`.
std::string pascalWords(const std::string& s) {
    std::string out;
    bool start = true;
    for (char c : s) {
        if (c == '_' || c == '-') { start = true; continue; }
        out += start && c >= 'a' && c <= 'z' ? static_cast<char>(c - 'a' + 'A') : c;
        start = false;
    }
    return out;
}
// A name spelled from a folder or file that starts with a digit gets a leading `_`, as Visual Studio maps a folder or
// project name to a default namespace (`3d` -> `_3d`, `03_enums.pg` -> `_03EnumsModule`; settled 2026-11-30).
std::string leadingDigitSafe(const std::string& s) {
    return !s.empty() && s[0] >= '0' && s[0] <= '9' ? "_" + s : s;
}
// A path's directory segments, `\` read as `/`, `.` dropped and `..` popped (lexical, like the origins).
std::vector<std::string> pathSegments(const std::string& path) {
    std::vector<std::string> out;
    std::string cur;
    auto flush = [&] {
        if (cur == "..") { if (!out.empty()) out.pop_back(); }
        else if (!cur.empty() && cur != ".") out.push_back(cur);
        cur.clear();
    };
    for (char c : path) {
        if (c == '/' || c == '\\') flush();
        else cur += c;
    }
    flush();
    return out;
}
std::string dirPart(const std::string& path) {
    const std::size_t at = path.find_last_of("/\\");
    return at == std::string::npos ? std::string() : path.substr(0, at);
}
std::string stemPart(const std::string& path) {
    std::string base = path.substr(path.find_last_of("/\\") == std::string::npos ? 0 : path.find_last_of("/\\") + 1);
    if (base.size() > 3 && base.compare(base.size() - 3, 3, ".pg") == 0) base.resize(base.size() - 3);
    return base;
}
std::string foldAscii(std::string s) {
    for (char& c : s)
        if (c >= 'A' && c <= 'Z') c = static_cast<char>(c - 'A' + 'a');
    return s;
}
std::vector<std::string> splitOn(const std::string& s, const std::string& sep) {
    std::vector<std::string> out;
    std::size_t from = 0;
    for (std::size_t at; (at = s.find(sep, from)) != std::string::npos; from = at + sep.size())
        out.push_back(s.substr(from, at - from));
    out.push_back(s.substr(from));
    return out;
}
} // namespace

// Each module's namespace and class (PRD §3.6, settled 2026-11-30): the namespace is the root namespace option followed
// by the module's directory relative to the source root (the pgconfig's directory; else the entry's), each folder name
// PascalCased and a dotted folder name read as several segments; the class is `<PascalStem><classSuffix>`. A std module
// sits in the root namespace (D12). Then the one collision rule left (D18): two members of one namespace — types the
// target emits as namespace members, and module classes — must not share a name (case-folded where the target ignores
// case), nor may a type share its name with a child namespace where that hides it (C#).
static LayoutInfo computeLayout(const Backend& backend, const CompilationUnit& unit, const SourceMap& sources,
                                int entryFileId, const std::string& entryPath, const std::string& sourceRoot,
                                const std::string& rootNs, const std::string& stdNs,
                                const std::map<std::string, ExternalModule>& externals,
                                DiagnosticBag& diags, bool syntheticEntry = false) {
    LayoutInfo info;
    const ModuleLayout& ml = backend.moduleLayout();
    if (!ml.present) return info;
    info.spec = &ml;
    info.rootNs = rootNs;
    info.stdNs = stdNs;
    const std::vector<std::string> ownRoot = pathSegments(sourceRoot.empty() ? dirPart(entryPath) : sourceRoot);
    auto join = [&](const std::string& from, const std::vector<std::string>& segs) {
        std::string ns = from;
        for (const auto& s : segs) ns += (ns.empty() ? "" : ml.separator) + s;
        return ns;
    };
    // One module, one class: a module the link registered twice (the ambient `lib` pass and an explicit import each
    // add their std modules) is keyed by its first file id.
    std::map<std::string, int> firstFid;
    // A module path that is not absolute (an in-memory resolver's `./geo/shapes`) is relative to the entry's folder.
    auto absolute = [](const std::string& p) {
        return !p.empty() && (p[0] == '/' || p[0] == '\\' || (p.size() > 1 && p[1] == ':'));
    };
    for (int fid = 1; fid < static_cast<int>(sources.files.size()); ++fid) {
        if (syntheticEntry && fid == entryFileId) continue; // P43 D14(c): compileMany's entry is no module, has no file
        const std::string& path = sources.files[fid];
        const int keyFid = firstFid.emplace(path, fid).first->second;
        if (path.rfind("std.", 0) == 0) { // std (and std.core): the root namespace (D12)
            info.nsOf[fid] = rootNs; // its functions; its types are in stdNs, which differs with the shared package (P47 D19)
            if (path == kCoreModuleName || !backend.preludePerFile()) {
                // kept in the prelude: one class (C#), or free helpers each file defines in its own namespace (PHP)
                info.classOf[fid] = ml.preludeClass;
            } else {
                // a std module with a file of its own (PHP): a class like a user module's, `std.text.utf8` ->
                // `StdTextUtf8Module` — a free function there would be out of reach of a sub-namespace (PHP falls back
                // from the current namespace to the GLOBAL one, never to the root)
                std::string cls;
                for (const auto& w : splitOn(path, ".")) cls += pascalWords(w);
                info.classOf[fid] = declkey::make(cls + ml.classSuffix, keyFid);
            }
            continue;
        }
        const bool unnamedEntry = fid == entryFileId && entryPath.empty();
        // P47: a module of another library has that library's source root and root namespace.
        const auto ext = externals.find(path);
        const bool external = ext != externals.end();
        const std::vector<std::string> root = external ? pathSegments(ext->second.sourceRoot) : ownRoot;
        std::string moduleRootNs = rootNs;
        if (external && ext->second.generate) { // P47 D14: `App\Libraries\X\Circuits`, apart from the application's own
            std::vector<std::string> own{"Libraries"};
            std::string name = ext->second.library;
            std::replace(name.begin(), name.end(), '/', '.');
            for (const auto& word : splitOn(name, "."))
                if (const std::string piece = leadingDigitSafe(pascalWords(!word.empty() && word[0] == '@' ? word.substr(1) : word)); !piece.empty())
                    own.push_back(piece);
            moduleRootNs = join(rootNs, own);
        } else if (external) {
            const auto o = ext->second.options.find(ml.rootOption);
            moduleRootNs = o == ext->second.options.end() ? std::string() : o->second;
        }
        std::vector<std::string> segs;
        if (!unnamedEntry) {
            const std::vector<std::string> dir =
                pathSegments(fid == entryFileId || absolute(path) ? dirPart(path) : dirPart(entryPath) + "/" + dirPart(path));
            bool inside = dir.size() >= root.size();
            for (std::size_t i = 0; inside && i < root.size(); ++i)
                inside = dir[i] == root[i] || foldAscii(dir[i]) == foldAscii(root[i]);
            if (!inside) {
                diags.error(SourcePos{1, 1, fid},
                            "module '" + path + "' lies outside the source root '" +
                                (sourceRoot.empty() ? dirPart(entryPath) : sourceRoot) + "': on target '" +
                                backend.name() + "' a module's namespace is its directory relative to that root (the "
                                "pgconfig's \"sourceRoot\", by default its own directory); move the module under it");
                continue;
            }
            for (std::size_t i = root.size(); i < dir.size(); ++i) {
                for (const auto& word : splitOn(dir[i], ".")) { // a dotted folder: several segments
                    const std::string piece = leadingDigitSafe(pascalWords(word));
                    if (piece.empty()) continue;
                    if (!isTargetIdentifier(piece, ml.identifierCharacters)) {
                        diags.error(SourcePos{1, 1, fid},
                                    "the folder '" + dir[i] + "' of module '" + path + "' gives the namespace segment '" +
                                        piece + "', which is not an identifier on target '" + backend.name() +
                                        "'; rename the folder");
                        segs.clear();
                        break;
                    }
                    segs.push_back(piece);
                }
            }
        }
        info.nsOf[fid] = join(moduleRootNs, segs);
        // A dotted stem (`app.helpers`, a logical name an in-memory resolver keeps, or a `my.util.pg` file) joins its
        // parts like a std module's name does: `AppHelpersModule`.
        std::string cls;
        for (const auto& w : splitOn(unnamedEntry ? std::string("main") : stemPart(path), ".")) cls += pascalWords(w);
        cls = leadingDigitSafe(cls) + ml.classSuffix;
        if (!isTargetIdentifier(cls, ml.identifierCharacters)) {
            diags.error(SourcePos{1, 1, fid}, "module '" + path + "' would get the class '" + cls + "' on target '" +
                                                  backend.name() + "', which is not an identifier; rename the file");
            continue;
        }
        info.classOf[fid] = declkey::make(cls, keyFid);
    }

    // The namespace rule. Each member: its printed name, the file declaring it, where, and what it is.
    struct Member {
        std::string name;
        int fid;
        SourcePos pos;
        std::string what;
    };
    std::map<std::string, std::map<std::string, std::vector<Member>>> byNs; // folded ns -> folded name -> members
    std::map<std::string, std::string> nsShown;                            // folded ns -> as spelled
    auto fold = [&](const std::string& s) { return ml.caseInsensitive ? foldAscii(s) : s; };
    auto add = [&](const std::string& keyed, int fid, SourcePos pos, const std::string& what) {
        if (keyed.empty()) return;
        const bool stdType = !declkey::isKey(keyed) && fid > 0 && fid < static_cast<int>(sources.files.size()) &&
                             sources.files[fid].rfind("std.", 0) == 0 && what != "the module class";
        if (declkey::isKey(keyed)) info.qualifiable.insert(keyed);
        else if (stdType && std::find(info.stdTypes.begin(), info.stdTypes.end(), keyed) == info.stdTypes.end()) {
            info.stdTypes.push_back(keyed);
            info.stdTypeModule[keyed] = sources.files[fid];
        }
        const std::string ns = fid == 0 ? rootNs : stdType ? stdNs : info.nsOfFile(fid); // 0: the std library class
        nsShown[fold(ns)] = ns;
        const std::string name = declkey::strip(keyed);
        byNs[fold(ns)][fold(name)].push_back({name, fid, pos, what});
    };
    std::set<std::string> classesAdded;
    for (const auto& [fid, cls] : info.classOf)
        if (!cls.empty() && declkey::isKey(cls) && classesAdded.insert(cls).second)
            add(cls, fid, SourcePos{1, 1, fid}, "the module class");
    if (!ml.preludeClass.empty()) add(ml.preludeClass, 0, SourcePos{}, "the std library class");
    auto kind = [&](const char* k) {
        return std::find(ml.namespaceMembers.begin(), ml.namespaceMembers.end(), k) != ml.namespaceMembers.end();
    };
    auto at = [](const SourcePos& name, const SourcePos& decl) { return name.line ? name : decl; };
    if (kind("record"))
        for (const auto& d : unit.records) add(d.name, d.pos.fileId, at(d.namePos, d.pos), "the record");
    if (kind("class"))
        for (const auto& d : unit.classes)
            if (!d.isExtern) add(d.name, d.pos.fileId, at(d.namePos, d.pos), "the class");
    if (kind("interface"))
        for (const auto& d : unit.interfaces) add(d.name, d.pos.fileId, at(d.namePos, d.pos), "the interface");
    if (kind("enum"))
        for (const auto& d : unit.enums) add(d.name, d.pos.fileId, at(d.namePos, d.pos), "the enum");
    for (const auto& d : unit.unions) {
        if (kind("union")) add(d.name, d.pos.fileId, at(d.namePos, d.pos), "the union");
        if (kind("unionCase"))
            for (const auto& c : d.cases) add(c.name, d.pos.fileId, c.pos.line ? c.pos : d.pos, "the union case");
    }
    auto where = [&](const Member& m) {
        if (m.fid <= 0 || m.fid >= static_cast<int>(sources.files.size())) return std::string("the std library");
        const std::string& f = sources.files[m.fid];
        return f.rfind("std.", 0) == 0 ? std::string("the std library") : "'" + f + "'";
    };
    for (const auto& [ns, names] : byNs)
        for (const auto& [n, all] : names) {
            // The std library class is a manifest-reserved identifier: a user name spelling it is refused as such
            // (checkReservedNames), with that message. It stays a member for the child-namespace rule below.
            std::vector<Member> members;
            for (const auto& m : all)
                if (m.what != "the std library class") members.push_back(m);
            if (members.size() < 2) continue;
            const Member& a = members[0];
            const Member& b = members[1];
            const Member& at2 = b.fid > 0 ? b : a; // report at a user declaration
            const std::string shown = nsShown[ns].empty() ? std::string("the global namespace")
                                                          : "namespace '" + nsShown[ns] + "'";
            diags.error(at2.pos, "'" + b.name + "' is declared twice in " + shown + " on target '" + backend.name() +
                                     "': " + a.what + " '" + a.name + "' in " + where(a) + " and " + b.what + " '" +
                                     b.name + "' in " + where(b) + " — a namespace holds one name once (one source "
                                     "folder is one namespace); rename one, or move its module to another folder");
        }
    // A std type is referred to by its bare name from every namespace (it sits in the root one, D12), so a user type of
    // that name in ANY namespace would hide it from the modules of its folder. (In the root namespace the rule above
    // already caught it.)
    {
        std::set<std::string> stdTypes;
        for (const auto& [ns, names] : byNs)
            for (const auto& [n, members] : names)
                for (const auto& m : members)
                    if (where(m) == "the std library" && m.what != "the module class" && m.what != "the std library class")
                        stdTypes.insert(n);
        for (const auto& [ns, names] : byNs) {
            if (ns == fold(stdNs)) continue;
            for (const auto& [n, members] : names)
                if (stdTypes.count(n))
                    for (const auto& m : members)
                        if (const auto x = externals.find(sources.files[m.fid]);
                            where(m) != "the std library" && (x == externals.end() || x->second.generate)) { // P47: its own build judged it
                            diags.error(m.pos, m.what + " '" + m.name + "' has the name of a std library type this build "
                                                        "uses: on target '" + backend.name() + "' it would hide that type "
                                                        "from the other modules of namespace '" + nsShown[ns] +
                                                        "'; rename it");
                            break;
                        }
        }
    }
    if (ml.namespacesHideTypes) {
        // `Root` + folder `line` = namespace `Root.Line`: inside `Root`, the name `Line` reads as that namespace.
        for (const auto& [fid, ns] : info.nsOf) {
            if (ns.size() <= rootNs.size()) continue;
            if (!rootNs.empty() && ns.compare(0, rootNs.size() + ml.separator.size(), rootNs + ml.separator) != 0) continue; // P47: another library's
            std::string parent = rootNs;
            for (const auto& child : splitOn(rootNs.empty() ? ns : ns.substr(rootNs.size() + ml.separator.size()),
                                             ml.separator)) {
                auto names = byNs.find(fold(parent));
                if (names != byNs.end())
                    if (auto hit = names->second.find(fold(child)); hit != names->second.end()) {
                        const Member& m = hit->second.front();
                        diags.error(m.pos, m.what + " '" + m.name + "' has the name of the namespace '" +
                                               (parent.empty() ? child : parent + ml.separator + child) +
                                               "' (a source folder) beside it: on target '" + backend.name() +
                                               "' the namespace would hide it; rename one");
                        names->second.erase(hit); // once
                    }
                parent = parent.empty() ? child : parent + ml.separator + child;
            }
        }
    }
    return info;
}

// Every free call, function reference, module-value read and extension call names its declaring module's class
// (`node.moduleClass`), from the file id lowering recorded. A target without a module layout reads none of it.
static void stampModuleClasses(ir::Module& m, const LayoutInfo& layout) {
    if (!layout.spec) return;
    std::function<void(ir::ExprPtr&)> expr;
    std::function<void(std::vector<ir::StmtPtr>&)> block;
    expr = [&](ir::ExprPtr& e) {
        if (!e) return;
        switch (e->kind) {
            case ir::ExprKind::Var: {
                auto& v = static_cast<ir::Var&>(*e);
                if (v.declFile) v.moduleClass = layout.classOfFile(v.declFile);
                break;
            }
            case ir::ExprKind::Call: {
                auto& c = static_cast<ir::Call&>(*e);
                if (c.isFree && c.declFile) c.moduleClass = layout.classOfFile(c.declFile);
                break;
            }
            case ir::ExprKind::MethodCall: {
                auto& mc = static_cast<ir::MethodCall&>(*e);
                if (mc.isExtension && mc.declFile) mc.moduleClass = layout.classOfFile(mc.declFile);
                break;
            }
            default: break;
        }
        ir::forEachChild(*e, expr, block);
    };
    block = [&](std::vector<ir::StmtPtr>& b) {
        for (auto& s : b)
            if (s) ir::forEachChild(*s, expr, block);
    };
    auto params = [&](std::vector<ir::Param>& ps) {
        for (auto& p : ps) expr(p.defaultValue);
    };
    for (auto* list : {&m.functions, &m.extensions})
        for (auto& f : *list) {
            params(f.params);
            block(f.body);
            expr(f.exprBody);
        }
    auto method = [&](ir::Method& mm) {
        params(mm.params);
        block(mm.body);
        expr(mm.exprBody);
        block(mm.setterBody);
    };
    for (auto& r : m.records) for (auto& mm : r.methods) method(mm);
    for (auto& c : m.classes) {
        for (auto& mm : c.methods) method(mm);
        params(c.initParams);
        block(c.superHoisted);
        for (auto& a : c.superArgs) expr(a);
        block(c.initBody);
        for (auto& fl : c.fields) {
            block(fl.hoisted);
            expr(fl.init);
        }
    }
    for (auto& g : m.globals) {
        block(g.hoisted);
        expr(g.init);
    }
    // A value whose module has a class is a static member of it, read through the class — never a global a body must
    // declare (PHP `global $x;`). Only a value of a class-less module (the core prelude on PHP) stays one.
    std::unordered_set<std::string> classed;
    for (const auto& g : m.globals)
        if (!layout.classOfFile(g.pos.fileId).empty()) classed.insert(g.name);
    auto prune = [&](std::vector<std::string>& refs) {
        refs.erase(std::remove_if(refs.begin(), refs.end(), [&](const std::string& n) { return classed.count(n) != 0; }),
                   refs.end());
    };
    for (auto* list : {&m.functions, &m.extensions})
        for (auto& f : *list) prune(f.globalRefs);
    for (auto& r : m.records) for (auto& mm : r.methods) prune(mm.globalRefs);
    for (auto& c : m.classes) for (auto& mm : c.methods) prune(mm.globalRefs);
}

// P43 D15: the last step of every emitted file. Module-level names reach the emitter as declaration keys (declkey.hpp),
// so the finished text still tells two same-named declarations apart; this is where the keys leave. A file that would
// print two DIFFERENT declarations under one spelling — a target namespace holds one, and Polyglot never renames a
// user declaration — is refused, naming both modules. A key byte that is left once the keys are stripped means a
// rule mangled a key: an internal error, never a silent spelling.
// A byte from 0x80 up is a name byte too: a namespace or module class spelled from a non-ASCII folder or file name
// (`日Module`, D18) is one identifier, and a key never sits inside a string literal (no source text can hold one).
static bool emittedNameByte(char c) {
    return std::isalnum(static_cast<unsigned char>(c)) || c == '_' || c == '$' || c == declkey::kOpen ||
           c == declkey::kClose || static_cast<unsigned char>(c) >= 0x80;
}
// The bare (keyless: std, or a function) names a file's import lines bring in — finishEmit counts each as one more
// declaration printed under its spelling. The lists are joined text (`a, b`, an overload's `f$i32 as f`).
// The names one joined import list binds in the importing file: each item's name, or its alias (`a as b` binds `b`).
static std::vector<std::string> boundImportNames(const std::string& list) {
    std::vector<std::string> out;
    for (std::size_t p = 0; p < list.size();) {
        const std::size_t q = list.find(", ", p);
        std::string item = list.substr(p, q == std::string::npos ? std::string::npos : q - p);
        if (const std::size_t as = item.find(" as "); as != std::string::npos) item = item.substr(as + 4);
        if (!item.empty()) out.push_back(item);
        if (q == std::string::npos) break;
        p = q + 2;
    }
    return out;
}
static std::set<std::string> bareImportedNames(const std::vector<ir::ModuleImport>& imports) {
    std::set<std::string> out;
    for (const auto& mi : imports)
        for (const std::string* list : {&mi.names, &mi.allNames, &mi.typeNames})
            for (const auto& n : boundImportNames(*list))
                if (!declkey::has(n)) out.insert(n);
    return out;
}

// P43 D16 (slice 14, R2): on a target whose file is one namespace that its imports bind names in (manifest
// `namespaceGranularity: "file"`: TS, Python), a function or extension name a module emits is a function of that
// module alone (lowering's extension names, sema's overload names), so an importer can meet one name twice: two
// modules' `twice`, or an imported `twice` beside its own `twice`. The clash is resolved in the IMPORTER, as an
// imported overload never renames the importer's own declarations: each imported name that another binding of
// the file shares is imported under an alias (`twice as twice$geom`; the target's rules mangle the `$` as they do
// an overload's), and every reference of this file to that declaration names the alias. Types and values are
// declaration keys: two of them in one file are the D15 error (finishEmit), never aliased.
static void aliasClashingImports(ir::Module& m, const std::function<int(const std::string&)>& fileIdOfOrigin) {
    std::map<std::string, int> uses; // a name bound in the file -> how many bindings share it
    auto own = [&](const std::string& n) { if (!n.empty()) ++uses[declkey::strip(n)]; };
    for (const auto& d : m.functions) own(d.mangledName.empty() ? d.name : d.mangledName);
    for (const auto& d : m.extensions) own(d.mangledName.empty() ? d.name : d.mangledName);
    for (const auto& d : m.globals) own(d.name);
    for (const auto& d : m.records) own(d.name);
    for (const auto& d : m.classes) own(d.name);
    for (const auto& d : m.interfaces) own(d.name);
    for (const auto& d : m.enums) own(d.name);
    for (const auto& d : m.unions) own(d.name);
    for (const auto& mi : m.imports) {
        if (mi.isNamespace) { own(mi.ns); continue; }
        std::set<std::string> once; // one module's list binds a name once
        for (const std::string* list : {&mi.names, &mi.allNames, &mi.typeNames})
            for (const auto& n : boundImportNames(*list))
                if (once.insert(declkey::strip(n)).second) ++uses[declkey::strip(n)];
    }
    // (declaring file, imported name) -> the alias; the aliased items move to an import of their own.
    std::map<std::pair<int, std::string>, std::string> alias;
    std::vector<ir::ModuleImport> extra;
    auto spellIdent = [](const std::string& s) {
        std::string out;
        for (char ch : s) {
            const bool word = (ch >= 'a' && ch <= 'z') || (ch >= 'A' && ch <= 'Z') || (ch >= '0' && ch <= '9') || ch == '_' ||
                              static_cast<unsigned char>(ch) >= 0x80;
            out += word ? ch : '_';
        }
        return out;
    };
    for (auto& mi : m.imports) {
        if (mi.isNamespace) continue;
        const int fid = fileIdOfOrigin(mi.canon);
        std::string moved;
        auto take = [&](std::string& list, bool dropOnly) {
            std::string keep;
            for (std::size_t p = 0; p < list.size();) {
                const std::size_t q = list.find(", ", p);
                const std::string item = list.substr(p, q == std::string::npos ? std::string::npos : q - p);
                const bool plain = item.find(" as ") == std::string::npos && !declkey::has(item);
                if (plain && uses[item] > 1 && fid) {
                    std::string& a = alias[{fid, item}];
                    if (a.empty()) {
                        a = item + "$" + spellIdent(mi.module);
                        for (int k = 2; uses.count(a); ++k) a = item + "$" + spellIdent(mi.module) + std::to_string(k);
                        uses[a] = 1;
                        if (!moved.empty()) moved += ", ";
                        moved += item + " as " + a;
                    }
                    if (dropOnly) { if (q == std::string::npos) break; p = q + 2; continue; }
                } else {
                    if (!keep.empty()) keep += ", ";
                    keep += item;
                }
                if (q == std::string::npos) break;
                p = q + 2;
            }
            list = keep;
        };
        take(mi.names, false);
        take(mi.allNames, true);
        if (moved.empty()) continue;
        ir::ModuleImport a;
        a.path = mi.path;
        a.package = mi.package;
        a.module = mi.module;
        a.canon = mi.canon;
        a.names = moved;
        extra.push_back(std::move(a));
    }
    if (alias.empty()) return;
    // An import left with nothing to bind drops out; each aliased group follows its module's import.
    std::vector<ir::ModuleImport> out;
    for (auto& mi : m.imports) {
        const std::string canon = mi.canon;
        const bool empty = !mi.isNamespace && mi.names.empty() && mi.allNames.empty() && mi.typeNames.empty();
        if (!empty) out.push_back(std::move(mi));
        for (auto& e : extra)
            if (!e.canon.empty() && e.canon == canon) { out.push_back(std::move(e)); e.canon.clear(); }
    }
    m.imports = std::move(out);
    // Every reference of this file's own code to an aliased declaration: a call, a function used as a value, an
    // extension called as a free function.
    std::function<void(ir::ExprPtr&)> expr;
    std::function<void(std::vector<ir::StmtPtr>&)> body = [&](std::vector<ir::StmtPtr>& b) {
        for (auto& s : b)
            if (s) ir::forEachChild(*s, expr, body);
    };
    expr = [&](ir::ExprPtr& e) {
        if (!e) return;
        if (e->kind == ir::ExprKind::Call) {
            auto& c = static_cast<ir::Call&>(*e);
            if (c.isFree && c.declFile)
                if (auto it = alias.find({c.declFile, c.mangledCallee.empty() ? c.callee : c.mangledCallee}); it != alias.end())
                    c.mangledCallee = it->second;
        } else if (e->kind == ir::ExprKind::MethodCall) {
            auto& mc = static_cast<ir::MethodCall&>(*e);
            if (mc.isExtension && mc.declFile)
                if (auto it = alias.find({mc.declFile, mc.freeName.empty() ? mc.method : mc.freeName}); it != alias.end())
                    mc.freeName = it->second;
        }
        ir::forEachChild(*e, expr, body);
    };
    auto params = [&](std::vector<ir::Param>& ps) { for (auto& p : ps) expr(p.defaultValue); };
    for (auto& f : m.functions) { params(f.params); body(f.body); expr(f.exprBody); }
    for (auto& f : m.extensions) { params(f.params); body(f.body); expr(f.exprBody); }
    for (auto& g : m.globals) { body(g.hoisted); expr(g.init); }
    auto method = [&](ir::Method& mm) { params(mm.params); body(mm.body); expr(mm.exprBody); body(mm.setterBody); };
    for (auto& r : m.records) for (auto& mm : r.methods) method(mm);
    for (auto& c : m.classes) {
        for (auto& mm : c.methods) method(mm);
        params(c.initParams);
        body(c.superHoisted);
        for (auto& a : c.superArgs) expr(a);
        body(c.initBody);
        for (auto& fl : c.fields) { body(fl.hoisted); expr(fl.init); }
    }
}
// P43 D18: on a module-layout target, `layout` and `here` (this file's namespace) qualify each standalone reference to a
// type, case or module class of ANOTHER namespace from the global namespace — never a member (after `.`, `::`, `->`,
// `\`), nor a key inside a longer identifier.
static std::string finishEmit(const std::string& code, const std::string& fileLabel, const SourceMap& sources,
                              DiagnosticBag& diags, const std::set<std::string>* bareImports = nullptr,
                              const LayoutInfo* layout = nullptr, const std::string& here = {}) {
    if (code.find(declkey::kOpen) == std::string::npos && code.find(declkey::kClose) == std::string::npos) return code;
    std::map<std::string, std::set<std::string>> spellings; // printed spelling -> the declarations printed as it
    std::vector<std::pair<std::size_t, std::string>> qualify; // (where a standalone reference starts, its prefix)
    for (std::size_t i = code.find(declkey::kOpen); i != std::string::npos; i = code.find(declkey::kOpen, i + 1)) {
        const std::size_t n = declkey::infixAt(code, i);
        if (!n) continue;
        std::size_t from = i;
        while (from > 0 && emittedNameByte(code[from - 1])) --from;
        const std::string raw = code.substr(from, i + n - from);
        std::string prefix;
        if (layout && layout->spec && layout->qualifiable.count(raw) &&
            (i + n >= code.size() || !emittedNameByte(code[i + n]))) {
            const char before = from > 0 ? code[from - 1] : '\0';
            const bool member = before == '.' || before == ':' || before == '\\' ||
                                (before == '>' && from > 1 && code[from - 2] == '-');
            if (!member) prefix = layout->prefixFor(declkey::fileOf(raw), here);
            if (!prefix.empty()) qualify.push_back({from, prefix});
        }
        spellings[prefix + declkey::strip(raw)].insert(raw);
        i += n - 1;
    }
    // A std declaration (or a function) imported under the spelling of a user declaration this file prints.
    if (bareImports)
        for (const auto& b : *bareImports)
            if (auto it = spellings.find(b); it != spellings.end()) it->second.insert(b);
    // Every module a spelling's keys come from (a composite such as `describe$List_A_B` can hold several).
    auto moduleOf = [&](const std::string& raw) {
        if (!declkey::has(raw)) return std::string("a module this file imports it from");
        std::set<int> fids;
        for (std::size_t i = raw.find(declkey::kOpen); i != std::string::npos; i = raw.find(declkey::kOpen, i + 1))
            if (const std::size_t n = declkey::infixAt(raw, i)) fids.insert(std::stoi(raw.substr(i + 1, n - 2)));
        std::string out;
        for (int fid : fids) {
            if (!out.empty()) out += ", ";
            out += fid >= 1 && fid < static_cast<int>(sources.files.size()) ? "'" + sources.files[fid] + "'"
                                                                              : std::string("another module");
        }
        return out;
    };
    for (const auto& [shown, raws] : spellings) {
        if (raws.size() < 2) continue;
        const std::string& a = *raws.begin();
        const std::string& b = *std::next(raws.begin());
        diags.error(SourcePos{1, 1, declkey::fileOf(b)},
                    fileLabel + " would print two different declarations as '" + shown + "' (declared in " + moduleOf(a) +
                        " and in " + moduleOf(b) + "): one file of the target is one namespace, and Polyglot never "
                        "renames a declaration; rename one, or keep them out of one file");
    }
    std::string qualified;
    if (!qualify.empty()) { // insert each prefix where its reference starts (positions ascend)
        std::size_t last = 0;
        for (const auto& [at, prefix] : qualify) {
            qualified.append(code, last, at - last);
            qualified += prefix;
            last = at;
        }
        qualified.append(code, last, std::string::npos);
    }
    std::string out = declkey::strip(qualify.empty() ? code : qualified);
    if (out.find(declkey::kOpen) != std::string::npos || out.find(declkey::kClose) != std::string::npos)
        diags.error(SourcePos{}, "internal error: " + fileLabel + " holds a malformed declaration key — a target rule "
                                 "changed a name's key bytes; this is a Polyglot bug, please report it");
    return out;
}

// P43 D14(c) (slice 14): compileMany's synthetic entry imports root `i` as the specifier `\x02root:<i>` (no source can
// spell the byte); this resolver answers it with the root's canonical path, serves the roots' sources from memory,
// and hands every other request to the host's resolver.
namespace {
class RootsResolver final : public ModuleResolver {
public:
    RootsResolver(ModuleResolver* inner, const std::vector<RootSource>& roots) : inner_(inner), roots_(roots) {}
    static std::string specifier(std::size_t i) { return std::string(1, '\x02') + "root:" + std::to_string(i); }
    std::optional<std::string> locate(const std::string& spec, const std::string& from) override {
        if (spec.size() > 6 && spec[0] == '\x02' && spec.compare(1, 5, "root:") == 0) {
            const std::size_t i = static_cast<std::size_t>(std::stoul(spec.substr(6)));
            if (i < roots_.size()) return roots_[i].path;
            return std::nullopt;
        }
        return inner_ ? inner_->locate(spec, from) : std::nullopt;
    }
    std::optional<std::string> read(const std::string& canon) override {
        for (const auto& r : roots_)
            if (r.path == canon) return r.source;
        return inner_ ? inner_->read(canon) : std::nullopt;
    }
    std::string explain(const std::string& spec, const std::string& from) override {
        return inner_ ? inner_->explain(spec, from) : std::string();
    }
    std::vector<std::string> implicitImports(const std::string& canon) override {
        return inner_ ? inner_->implicitImports(canon) : std::vector<std::string>();
    }

private:
    ModuleResolver* inner_;
    const std::vector<RootSource>& roots_;
};
} // namespace

// The one compile pipeline. `sharedOnly` (P40 §0, the shared prelude's phase 2) emits ONLY the prelude,
// pruned to the union reach handed in; `source` then just links the std modules that union came from.
// P43 D14(c) (slice 14): `many` compiles those roots together (compileMany) — a synthetic entry links them as modules,
// and `manyOut` receives one result per root; left empty when they cannot share one compile (any early return).
static EmitResult compileImpl(const std::string& source, const BackendHandle& target, ModuleResolver* resolver,
                              const LibConfig& lib, const std::string& entryPath, const PreludeReach* sharedOnly,
                              const std::vector<RootSource>* many = nullptr, std::vector<EmitResult>* manyOut = nullptr) {
    EmitResult result;
    DiagnosticBag diags;
    std::optional<RootsResolver> rootsResolver;
    if (many) {
        rootsResolver.emplace(resolver, *many);
        resolver = &*rootsResolver;
    }

    if (!target.ok()) { // validated at resolve; refuse here so callers can't emit with a bad handle
        diags.error({}, target.error());
        result.diagnostics = diags.items();
        return result;
    }

    // P38/issue #69: stamp real fileIds on the BUILD path too. Before this, compile() lexed with no fileId
    // and handed runFrontEnd a null SourceMap, so every token of every module in the closure was fileId 0 —
    // origin info was unavailable to the emitter, and every diagnostic was misattributed to the entry file.
    // The entry keeps id 1 (analyze() establishes that invariant and the LSP's `fileId != 1` filter relies
    // on it). The path is stored verbatim; canonicalization is the caller's job (the Core does no IO).
    const std::string entryKey = entryPath.empty() ? "<entry>" : entryPath;
    const int entryFileId = result.sources.add(entryKey);

    CompilationUnit unit;
    if (many) { // P43 D14(c): the synthetic entry — a bare import of every root, nothing else
        for (std::size_t i = 0; i < many->size(); ++i) {
            ImportDecl d;
            d.path = RootsResolver::specifier(i);
            d.pos = SourcePos{1, 1, entryFileId};
            unit.imports.push_back(std::move(d));
        }
    } else {
        PhaseTimer timer("link"); // P43 S1: the entry's parse (a cache copy) counts with the rest of linking
        if (!parseCached(entryKey, source, entryFileId, diags, unit)) { result.diagnostics = diags.items(); return result; }
    }

    ImportGraph importGraph; // §4.5: user cross-module import edges, keyed by importer ("" = entry)
    std::set<std::string> importedStd; // P42: the std modules a user module or the lib config imports
    ModuleEdges moduleEdges;           // P43 D16 (slice 14): each module's downward closure (ModuleEdges::closureOf)
    if (!runFrontEnd(unit, resolver, lib, diags, nullptr, nullptr, &result.sources, &importGraph, &importedStd,
                     &moduleEdges, many != nullptr, target.name())) {
        result.diagnostics = diags.items();
        return result;
    }
    if (lib.library) // P47 D17: another project's `Meta` query may ask for an attribute that no query here does
        for (const auto& r : unit.records)
            if (r.isAttribute && std::find(unit.metaMaterialized.begin(), unit.metaMaterialized.end(), r.name) == unit.metaMaterialized.end())
                unit.metaMaterialized.push_back(r.name);
    // P43 D14(c): each root's closure — what compileMany holds each root's result to. (The core-type check covers
    // every user module, roots included: runFrontEnd, slice 14b.)
    std::vector<std::set<std::string>> rootClosure; // per root: it, its imports' closure, the ambient modules
    if (many)
        for (const auto& r : *many) rootClosure.push_back(moduleEdges.closureOf(r.path));

    std::optional<PhaseTimer> targetTimer;
    targetTimer.emplace("target checks"); // P43 S1: overlays, capabilities, options, reserved names
    injectStdOverlays(unit, *target.backend()); // the plugin's std arms land on the skeletons (P19 s9b)

    // §3.E: refuse any used feature this target can't emit, before lowering/emitting (never miscompile).
    checkCapabilities(unit, *target.backend(), diags);

    // §4.5 module linking: distinct imported-user-module origins present in the linked unit (non-entry,
    // non-prelude). Empty => a single-file program: take the exact historical path (byte-identical output).
    std::set<std::string> userOrigins;
    auto note = [&](const std::string& o) { if (!o.empty() && o != kPreludeOrigin) userOrigins.insert(o); };
    for (const auto& d : unit.enums)      note(d.originModule);
    for (const auto& d : unit.unions)     note(d.originModule);
    for (const auto& d : unit.records)    note(d.originModule);
    for (const auto& d : unit.classes)    note(d.originModule);
    for (const auto& d : unit.interfaces) note(d.originModule);
    for (const auto& d : unit.values)     note(d.originModule);
    for (const auto& d : unit.functions)  note(d.originModule);
    for (const auto& d : unit.extensions) note(d.originModule);

    // P47 (issue #129): the modules of other libraries. They are checked and lowered with the rest, and never emitted.
    std::map<std::string, ExternalModule> externals; // canon -> its library
    std::map<std::string, ExternalModule> generated; // P47 D14: a library's modules that this application generates itself
    if (lib.stdPackage != StdPackage::None && target.backend()->stdPackage().empty()) {
        diags.error({}, "target '" + target.name() + "' has no shared std package (its plugin declares no 'stdPackage'), so it "
                        "cannot build a Polyglot library or a project that uses one");
        result.diagnostics = diags.items();
        return result;
    }
    if (lib.externalModule) {
        std::set<std::string> unpublished;
        for (const auto& o : userOrigins) {
            std::optional<ExternalModule> x = lib.externalModule(target.name(), o);
            if (!x) continue;
            if (x->importRoot.empty() && x->generate) { generated.emplace(o, std::move(*x)); continue; }
            if (x->importRoot.empty() && unpublished.insert(x->library).second)
                diags.error({}, "library '" + x->library + "' is not published for target '" + target.name() +
                                    "': its polyglot-library.json names no package for it");
            externals.emplace(o, std::move(*x));
        }
        if (diags.hasErrors()) { result.diagnostics = diags.items(); return result; }
    }

    // P40 B1: resolve every emitted file's target options against the plugin's declared `options` (unknown /
    // pattern-mismatch refuse), then hold closure-scoped options to one value across the closure — files that
    // reference each other must agree on, e.g., the namespace their declarations live in, or they cannot link.
    std::map<std::string, std::map<std::string, std::string>> fileOptions; // origin ("" = entry) -> resolved
    {
        std::set<std::string> reported;
        auto resolveFor = [&](const std::string& origin) {
            std::map<std::string, std::string> given;
            const auto x = externals.find(origin); // P47: a library's own options, not this project's
            if (x != externals.end()) given = x->second.options;
            else if (lib.targetOptions) given = lib.targetOptions(target.name(), origin);
            std::string err;
            if (resolveTargetOptions(*target.backend(), given, fileOptions[origin], err)) return;
            if (x != externals.end()) err = "library '" + x->second.library + "': " + err;
            if (reported.insert(err).second) diags.error({}, err);
        };
        if (many) { // P43 D14(c): each root is its closure's entry; the synthetic entry takes the first root's options
            for (const auto& r : *many) resolveFor(r.path);
            for (const auto& o : userOrigins) resolveFor(o);
            if (diags.hasErrors()) return result;
            for (const auto& d : target.backend()->options()) {
                if (!d.closureScope) continue;
                for (std::size_t i = 0; i < many->size(); ++i) {
                    const std::string& want = fileOptions[(*many)[i].path][d.name];
                    if (want != fileOptions[(*many)[0].path][d.name]) return result; // the roots disagree: no sharing
                    for (const auto& o : userOrigins)
                        if (!externals.count(o) && rootClosure[i].count(o) && fileOptions[o][d.name] != want) return result; // its own error
                }
            }
            fileOptions[""] = fileOptions[(*many)[0].path];
        } else {
            resolveFor("");
            for (const auto& o : userOrigins) resolveFor(o);
        }
        if (!diags.hasErrors() && !many) {
            const std::string entryName = entryPath.empty() ? std::string("<entry>") : entryPath;
            for (const auto& d : target.backend()->options()) {
                if (!d.closureScope) continue;
                const std::string& want = fileOptions[""][d.name];
                for (const auto& o : userOrigins) {
                    if (externals.count(o)) continue; // P47: another library's namespace is its own
                    const std::string& got = fileOptions[o][d.name];
                    if (got == want) continue;
                    diags.error({}, "target option '" + target.name() + "." + d.name +
                                        "' must agree across one import closure (scope \"closure\"): '" + entryName +
                                        "' resolves '" + want + "' but its import '" + o + "' resolves '" + got + "'");
                    break;
                }
            }
        }
        if (diags.hasErrors()) { result.diagnostics = diags.items(); return result; }
        result.targetOptions = fileOptions[""];
    }
    // A `reserve` option's resolved value is a name the generated code claims (the C# wrapper class).
    std::vector<std::pair<std::string, std::string>> optionReserved;
    for (const auto& d : target.backend()->options()) {
        if (!d.reserve) continue;
        std::set<std::string> vals;
        for (const auto& [origin, opts] : fileOptions) {
            auto it = opts.find(d.name);
            if (it != opts.end() && !it->second.empty() && vals.insert(it->second).second)
                optionReserved.push_back({d.name, it->second});
        }
    }
    auto optionsOf = [&](const std::string& origin) -> const std::map<std::string, std::string>& {
        auto it = fileOptions.find(origin);
        return it != fileOptions.end() ? it->second : fileOptions[""];
    };

    // P43 D18: on a target with a module layout, each module's namespace and class — and the namespace collision rule.
    // The module classes are generated names: a user identifier spelling one is refused like an option's class was.
    const ModuleLayout& moduleLayout = target.backend()->moduleLayout();
    // P43 D14(c): without a source root, a root's namespaces are relative to its OWN folder — roots of several folders
    // cannot share one layout.
    if (many && moduleLayout.present && lib.sourceRoot.empty())
        for (const auto& r : *many)
            if (dirPart(r.path) != dirPart((*many)[0].path)) return result;
    std::map<std::string, ExternalModule> libraryModules = externals; // P47: with their own source root and namespace
    libraryModules.insert(generated.begin(), generated.end());
    const LayoutInfo layout =
        computeLayout(*target.backend(), unit, result.sources, entryFileId, many ? (*many)[0].path : entryPath,
                      lib.sourceRoot,
                      lib.stdPackage == StdPackage::Build ? target.backend()->stdPackage() // the package is all std
                      : moduleLayout.rootOption.empty() ? std::string() : optionsOf("").count(moduleLayout.rootOption)
                                                                            ? optionsOf("").at(moduleLayout.rootOption)
                                                                            : std::string(),
                      lib.stdPackage != StdPackage::None ? target.backend()->stdPackage()
                      : moduleLayout.rootOption.empty() || !optionsOf("").count(moduleLayout.rootOption)
                          ? std::string() : optionsOf("").at(moduleLayout.rootOption),
                      libraryModules, diags, many != nullptr);
    if (diags.hasErrors()) { result.diagnostics = diags.items(); return result; }
    {
        std::set<std::string> classes;
        for (const auto& [fid, cls] : layout.classOf)
            if (!cls.empty() && classes.insert(declkey::strip(cls)).second) optionReserved.push_back({"", declkey::strip(cls)});
    }

    // P19 §7: user identifiers colliding with the target's generated names/globals (or pgconfig-forbidden
    // names) refuse here — the silent-collision miscompiles, made loud.
    std::set<int> libraryFiles; // P47: a library's names were accepted when it was packed, under its own config
    for (std::size_t i = 1; i < result.sources.files.size(); ++i)
        if (externals.count(result.sources.files[i])) libraryFiles.insert(static_cast<int>(i));
    std::set<int> generatedFiles; // P47 D14: the target's own names count for these, this project's `forbiddenIdentifiers` do not
    for (std::size_t i = 1; i < result.sources.files.size(); ++i)
        if (generated.count(result.sources.files[i])) generatedFiles.insert(static_cast<int>(i));
    checkReservedNames(unit, *target.backend(), lib.forbiddenIdentifiers, diags, &optionReserved, &libraryFiles, &generatedFiles);
    if (diags.hasErrors()) { result.diagnostics = diags.items(); return result; }

    // §4.5 / issue #14: for a multi-file PROJECT build, a target may hoist the shared prelude
    // (Option/Some/None + the program wrapper) into one reserved `__polyglot_prelude` file instead of
    // inlining it, so N independent link roots don't each emit it (C#: CS0101/CS8863 in one assembly).
    // P39: manifest data (`sharedPreludeFile`), not a target-name comparison — the Core never asks
    // "is this C#?".
    // P43 D18/D12: the prelude-origin (core + std) declarations of a module-layout target live in the ROOT namespace;
    // an entry in another namespace cannot hold them (one file is one namespace), so they move to their own file.
    const bool entryOffRoot = layout.spec && !moduleLayout.preludeClass.empty() &&
                              layout.nsOfFile(entryFileId) != layout.rootNs;
    const bool splitPrelude = !sharedOnly && target.backend()->sharedPreludeFile() &&
                              (lib.sharedPrelude || entryOffRoot);

    // P40 A2 backstop: an expression lowering had no rule for is a compiler bug — report it and write nothing,
    // instead of shipping the `__polyglot_unlowered_expr__` placeholder (a runtime-only failure on TS/Python/PHP).
    auto loweringFailed = [&](const ir::Module& m) {
        for (const auto& f : m.loweringFailures)
            if (!f.message.empty()) diags.error(f.pos, f.message); // P42 D21: the declarations' fault (a name clash)
            else diags.error(f.pos, "internal compiler error: no lowering for " + f.kind +
                                        " expression — this is a Polyglot bug, please report it");
        return !m.loweringFailures.empty();
    };

    // The unit is lowered ONCE (P41 D13, issue #76): the Lowerer needs the full type universe, and the
    // flat-namespace features (overload mangling, extension disambiguation, prelude reach) are unit-wide by design
    // (P40 D16). A partitioned emit slices every output file out of this one module.
    targetTimer.reset();
    std::optional<PhaseTimer> lowerTimer;
    lowerTimer.emplace("lower"); // P43 S1
    ir::Module whole = lower(unit, target.name());
    lowerTimer.reset();
    PhaseTimer emitTimer("emit"); // P43 S1: slicing + every emitted file, to the end of the compile
    if (loweringFailed(whole)) { result.diagnostics = diags.items(); return result; } // P40 A2: write nothing
    stampModuleClasses(whole, layout); // P43 D18
    // P42 D21: where every file carries its own prelude (manifest `preludePerFile`), each non-core std module with
    // emitted declarations becomes a shared file of its own; C# keeps them in the entry or the shared prelude.
    // P47 D19: with the shared package, the std types come from it, like another library's module; the functions do not.
    std::map<std::string, std::string> packagedTypes; // their origin -> their std module
    std::set<std::string> packageKeeps;               // building the package: the names it holds
    if (lib.stdPackage == StdPackage::Use) {
        packagedTypes = moveStdTypesToPackage(whole, result.sources, target.backend()->preludePerFile());
        // A std module gets a file here when this project's own modules import it or call it, not when a library does. The
        // ambient modules (`lib`) include the libraries' too, so of those only a called one gets a file.
        importedStd.clear();
        for (const auto& [importer, imports] : moduleEdges.edges)
            if (!externals.count(importer) && !ir::isStdOrigin(importer))
                for (const auto& canon : imports)
                    if (ir::isStdOrigin(canon)) importedStd.insert(canon);
    } else if (lib.stdPackage == StdPackage::Build)
        packageKeeps = keepStdTypesOnly(whole, result.sources);
    for (const auto& [origin, mod] : packagedTypes)
        externals.emplace(origin, ExternalModule{"std", target.backend()->stdPackage(), stdPackageModule(mod), {}, {}});
    const std::set<std::string> stdOrigins =
        target.backend()->preludePerFile() && !sharedOnly
            ? moveStdModulesOutOfPrelude(whole, result.sources, importedStd,
                                         [&](const std::string& o) { return !externals.count(o); })
            : std::set<std::string>();

    // Empty user and std origins => a single-file program: take the exact historical path (byte-identical output).
    if (userOrigins.empty() && stdOrigins.empty() && !splitPrelude && packagedTypes.empty() && !sharedOnly && !many) { // single-file
        ir::Module& module = whole;
        pruneUnreachablePrelude(module); // P40 §0: only the prelude this program reaches
        deriveAttrImports(module);       // P41 D5: the import lines the kept declarations use
        module.options = optionsOf(""); // P40 B1: rules read `option.<name>` (defaults = byte-identical)
        if (layout.spec) { // P43 D18
            module.moduleNamespace = layout.nsOfFile(entryFileId);
            module.moduleClass = layout.classOfFile(entryFileId);
            module.stdFunctionsInternal = lib.stdPackage != StdPackage::None;
            const std::set<std::string> closure = moduleEdges.closureOf("");
            module.stdTypeImports = layout.stdTypeImportsFor(module.moduleNamespace, &closure);
        }
        module.originInfo = lib.originInfo;      // P38: off => byte-identical
        module.sourceFiles = result.sources.files;
        if (lib.originInfo && lib.originBaseDir) module.originBaseDir = lib.originBaseDir(""); // P40 B7
        if (lib.originInfo) {
            // P38: collect per-line origins alongside the code. The host turns them into a sidecar — the
            // Core never learns where a file is routed, so it cannot compute map-relative paths itself.
            std::vector<std::array<int, 3>> origins;
            result.code = finishEmit(target.backend()->emitWithOrigins(module, origins), "the output file",
                                     result.sources, diags, nullptr, &layout, module.moduleNamespace);
            for (const auto& o : origins) result.origins.push_back(OriginRecord{o[0], o[1], o[2]});
        } else {
            result.code = finishEmit(target.backend()->emit(module), "the output file", result.sources, diags, nullptr,
                                     &layout, module.moduleNamespace);
        }
        result.diagnostics = diags.items(); // warnings reach the host on success too (P40 A1)
        result.ok = !diags.hasErrors();     // P43 D15: finishEmit refuses a file that prints two declarations as one
        return result;
    }

    // Partitioned emit (P41 D13, issue #76): one file per user module + the entry (+ a shared prelude file for
    // C# project builds, + one file per std module on a per-file-prelude target, P42 D21). Every output file is a
    // SLICE of the one lowered module (ModuleSlice): the declarations whose originModule it keeps, nothing
    // re-lowered. Basenames must be unique across the closure (flat output), compared case-folded: the files share a
    // directory, which may be case-insensitive.
    std::map<std::string, std::string> baseByCanon; // canon -> emitted basename
    std::set<std::string> seenBase;                 // folded
    for (const auto& canon : stdOrigins) {
        const std::string base = lib.stdPackage == StdPackage::Build ? stdPackageModule(canon) : stdModuleBasename(canon);
        // `std.a_b` and `std.a.b` would both be `__polyglot_std_a_b`: the registry must never name two such modules.
        if (!seenBase.insert(foldBasename(base)).second) {
            diags.error({}, "internal compiler error: two std modules map to the file '" + base +
                                "' — this is a Polyglot bug, please report it");
            result.diagnostics = diags.items();
            return result;
        }
        baseByCanon[canon] = base;
    }
    for (const auto& [origin, mod] : packagedTypes) baseByCanon[origin] = stdPackageModule(mod); // P47 D19: no file here
    for (const auto& canon : userOrigins) {
        std::string base = moduleBasename(canon);
        if (foldBasename(base) == kPreludeBasename) {
            diags.error({}, std::string("module '") + canon + "' uses the reserved basename '" + kPreludeBasename + "'");
            result.diagnostics = diags.items();
            return result;
        }
        if (isReservedStdBasename(base)) { // P42 D21: the std modules' shared files
            diags.error({}, std::string("module '") + canon + "' uses the reserved basename prefix '" +
                                kStdBasenamePrefix + "' (the std modules' shared files); rename the file");
            result.diagnostics = diags.items();
            return result;
        }
        if (externals.count(canon)) { baseByCanon[canon] = base; continue; } // P47: it gets no file here
        // P47 D14: a generated library has a folder of its own, so its file may have the name of one of the application's.
        const std::string folder = generated.count(canon) && lib.moduleOutputDir ? lib.moduleOutputDir(canon) + "/" : std::string();
        if (!seenBase.insert(folder + foldBasename(base)).second) {
            diags.error({}, "module linking: two imported modules share the basename '" + base +
                                "' (v1 emits flat output; give them distinct file names)");
            result.diagnostics = diags.items();
            return result;
        }
        baseByCanon[canon] = base;
    }

    // P39: manifest data (`preludePerFile`). Targets whose modules don't share a link root (TS/Python/PHP)
    // need the prelude in every emitted file; C# keeps it in the entry, or in its own file when split.
    // This is load-bearing for origins, not cosmetic: prelude prepending shifts every recorded origin
    // line, and Python — the only target declaring preludes — gains a source-map sink in this milestone.
    const bool preludeEverywhere = target.backend()->preludePerFile();
    // P43 D11: where the host routes files (crossDirImports), a std file's origin (its logical `std.` name) goes to
    // the host too, which answers with the target's shared directory — one copy per build, not one per entry folder.
    std::function<std::string(const std::string&)> outDirOf;
    if (lib.moduleOutputDir)
        outDirOf = [&lib](const std::string& origin) { return lib.moduleOutputDir(origin); };
    // P38: the origin list produced by the most recent emitKeep() call, stashed onto the matching output
    // below. Each emitted file has its own line numbering, so origins cannot be accumulated across them.
    std::vector<OriginRecord> lastOrigins;

    // ---- Whole-module facts, read ONCE off `whole` (a slice only ever sees its own declarations) ----------
    // P40 B3: every name each user module emits (functions under their emitted, possibly mangled, name),
    // for the importers that import it bare. Read off the lowered module, so it is exactly what is emitted.
    std::map<std::string, std::string> allNamesByCanon;
    // P40 review r3: a named import of an OVERLOADED function names every overload's emitted (mangled) name —
    // `import { check } from "./ov"` used to name `check` while ov exported `check$i32` (TS2305, Python ImportError).
    std::map<std::string, std::map<std::string, std::vector<std::string>>> fnNamesByCanon;
    // Review r7: per module, the declarations this target emits with no runtime binding (manifest data):
    // name -> 't' (a type only: `typeNames`) or 'u' (no export under that name: dropped).
    std::map<std::string, std::map<std::string, char>> unboundByCanon;
    // P47 D1 (#131): the names each module emits on this target, without their module key. The one test of whether an
    // import may name something; a module that emits nothing has no entry.
    std::map<std::string, std::set<std::string>> emittedByCanon;
    // Review r7: every interface name of the closure — a file keeps only its own declarations, but a class
    // implementing an IMPORTED interface still needs TS/PHP `implements`.
    std::vector<std::string> allInterfaceNames;
    {
        const ir::Module& m = whole;
        // An `actual` for another target is in the module, but this target does not emit it (P47 D1).
        auto emittedHere = [&](const ir::Function& d) {
            return d.actualTarget.empty() || d.actualTarget == target.backend()->name();
        };
        for (const auto& d : m.functions)
            if (emittedHere(d) && d.originModule != kPreludeOrigin && !d.originModule.empty() && !d.mangledName.empty() && d.mangledName != d.name)
                fnNamesByCanon[d.originModule][d.name].push_back(d.mangledName);
        for (const auto& d : m.extensions) // r6: an extension emitted under its free-function name (a shared name)
            if (d.originModule != kPreludeOrigin && !d.originModule.empty() && !d.mangledName.empty() && d.mangledName != d.name)
                fnNamesByCanon[d.originModule][d.name].push_back(d.mangledName);
        {
            std::map<std::string, std::set<std::string>> byOrigin;
            auto add = [&](const std::string& origin, const std::string& n) {
                if (!n.empty() && origin != kPreludeOrigin && !origin.empty()) byOrigin[origin].insert(n);
            };
            for (const auto& d : m.enums) add(d.originModule, d.name);
            for (const auto& d : m.unions) add(d.originModule, d.name);
            for (const auto& d : m.records) add(d.originModule, d.name);
            for (const auto& d : m.classes) add(d.originModule, d.name);
            for (const auto& d : m.interfaces) add(d.originModule, d.name);
            for (const auto& d : m.globals) add(d.originModule, d.name);
            for (const auto& d : m.extensions) add(d.originModule, d.mangledName.empty() ? d.name : d.mangledName);
            for (const auto& d : m.functions) // P44 D14 (#103): a module-private helper is no name an importer names
                if (!d.modulePrivate && emittedHere(d)) add(d.originModule, d.mangledName.empty() ? d.name : d.mangledName);
            for (const auto& [origin, names] : byOrigin)
                for (const auto& n : names) emittedByCanon[origin].insert(declkey::strip(n));
            // A union's cases are names of its module too; `unboundImports` says where they have no binding.
            for (const auto& d : m.unions)
                if (d.originModule != kPreludeOrigin && !d.originModule.empty())
                    for (const auto& c : d.cases) emittedByCanon[d.originModule].insert(declkey::strip(c.name));
            for (const auto& [origin, names] : byOrigin) {
                std::string joined;
                for (const auto& n : names) { if (!joined.empty()) joined += ", "; joined += n; }
                allNamesByCanon[origin] = joined;
            }
            // Review r7: a renamed extension shares its name with a declaration emitted under the PLAIN name (a
            // module value, a function, a type) — a named import of that name brings in both.
            for (auto& [origin, byName] : fnNamesByCanon) {
                auto emitted = byOrigin.find(origin);
                if (emitted == byOrigin.end()) continue;
                for (auto& [name, spelled] : byName)
                    if (emitted->second.count(name) && std::find(spelled.begin(), spelled.end(), name) == spelled.end())
                        spelled.push_back(name);
            }
        }
        auto classify = [&](const std::vector<std::string>& kinds, char how) {
            for (const std::string& kind : kinds) {
                auto put = [&](const std::string& origin, const std::string& n) {
                    if (origin != kPreludeOrigin && !origin.empty()) unboundByCanon[origin][n] = how;
                };
                if (kind == "union") for (const auto& d : m.unions) put(d.originModule, d.name);
                else if (kind == "unionCase") { for (const auto& d : m.unions) for (const auto& c : d.cases) put(d.originModule, c.name); }
                else if (kind == "interface") for (const auto& d : m.interfaces) put(d.originModule, d.name);
            }
        };
        classify(target.backend()->typeOnlyImports(), 't');
        classify(target.backend()->unboundImports(), 'u');
        for (const auto& d : m.interfaces) allInterfaceNames.push_back(d.name);
    }
    // P40 §0: what the whole closure reaches of the prelude — the union a file holding the prelude on behalf of
    // OTHER files (the C# entry, or the split prelude file) keeps. Computed at most once, on demand.
    std::optional<std::set<std::string>> closureReach;
    auto wholeReach = [&]() -> const std::set<std::string>& {
        if (!closureReach) // P47: what only another library's code reaches is in that library's package
            closureReach = externals.empty() ? preludeReach(whole)
                                             : preludeReachOf(whole, [&](const std::string& o) { return !externals.count(o); });
        return *closureReach;
    };
    // P42 R8 (D16): every origin's declaration slots, once — `whole` is final here, and a slice returns what it
    // borrows slot for slot. The closure-wide index the import completion reads is built once too, on first use
    // (a target that links without imports never asks), instead of once per emitted file.
    const SlotsByOrigin slots = slotsByOrigin(whole);
    std::optional<ClosureIndex> closureIndex;

    // P43 D18: an emitted file's origin -> its file id (a module's canonical path and a std module's name are its
    // SourceMap entry; the prelude file has none: 0).
    std::map<std::string, int> fileIdByOrigin;
    for (std::size_t f = 1; f < result.sources.files.size(); ++f)
        fileIdByOrigin.emplace(result.sources.files[f], static_cast<int>(f));
    for (const auto& [origin, mod] : packagedTypes)
        if (auto it = fileIdByOrigin.find(mod); it != fileIdByOrigin.end()) fileIdByOrigin.emplace(origin, it->second);
    auto fileIdOfOrigin = [&](const std::string& origin) {
        auto it = fileIdByOrigin.find(origin);
        return it == fileIdByOrigin.end() ? 0 : it->second;
    };

    // Emit one file: slice `whole` to the `keep`-origin decls, set link/access, resolve imports, emit.
    // P40 §0: `forcedReach` names prelude declarations reached ELSEWHERE (the shared prelude's union across
    // roots); null = compute it here. A per-file-prelude target keeps only what THIS file reaches.
    std::set<std::string> importNamesRefused; // P43 D13: each refused dotted import name, reported once
    auto emitKeep = [&](const std::set<std::string>& keep, const std::string& importOrigin,
                        const std::set<std::string>* forcedReach = nullptr) -> std::string {
        const bool holdsPrelude = keep.count(kPreludeOrigin) != 0;
        const bool holdsForOthers = holdsPrelude && !preludeEverywhere;
        if (holdsForOthers && !forcedReach) forcedReach = &wholeReach();
        // P40 review r6 #6: read off the WHOLE module — the other modules' declarations are what it resolves (so
        // before the slice borrows any of them).
        std::map<std::string, std::set<std::string>> spelledRefs;
        if (!target.backend()->linksWithoutImports()) {
            if (!closureIndex) closureIndex.emplace(whole, slots);
            spelledRefs = crossModuleReferences(*closureIndex, importOrigin, holdsPrelude);
        }
        ModuleSlice slice(whole, slots, keep); // borrows this file's declarations; returns them on scope exit
        ir::Module& m = slice.module;
        if (holdsPrelude) slice.pruneUnreachablePrelude(holdsForOthers ? forcedReach : nullptr);
        // P42 R8: the closure-wide lists every file reads are LENT to the slice (swapped in, swapped back on scope
        // exit — this guard is declared after the slice, so it runs first), not copied per file: O(closure) each.
        struct Loan {
            ir::Module& m;
            std::vector<std::string>& interfaces;
            std::vector<std::string>& files;
            Loan(ir::Module& mod, std::vector<std::string>& i, std::vector<std::string>& f)
                : m(mod), interfaces(i), files(f) {
                m.linkedInterfaceNames.swap(interfaces);
                m.sourceFiles.swap(files);
            }
            ~Loan() {
                m.linkedInterfaceNames.swap(interfaces);
                m.sourceFiles.swap(files);
            }
            Loan(const Loan&) = delete;
            Loan& operator=(const Loan&) = delete;
        } loan(m, allInterfaceNames, result.sources.files); // review r7 / P38
        m.externTypes = whole.externTypes;          // the target's extern spellings: every file consults them
        deriveAttrImports(m);                       // P41 D5: exactly the lines this file's declarations use
        m.linked = true;
        m.options = optionsOf(importOrigin); // the prelude file (importOrigin = its basename) takes the entry's
        if (layout.spec) { // P43 D18: the prelude file is in the root namespace, holding no module's class
            const int fid = importOrigin.empty() ? entryFileId : fileIdOfOrigin(importOrigin);
            m.moduleNamespace = fid ? layout.nsOfFile(fid) : layout.rootNs;
            m.stdNamespace = !packagedTypes.empty() && m.moduleNamespace != layout.stdNs ? layout.stdNs : std::string();
            m.stdFunctionsInternal = lib.stdPackage != StdPackage::None;
            m.moduleClass = fid ? layout.classOfFile(fid) : std::string();
            // P43 D16 (slice 14): a module's file names the std types of its own downward closure (a std file and the
            // prelude file are in the root namespace, which names none)
            const bool userFile = importOrigin.empty() || moduleEdges.edges.count(importOrigin) ||
                                  (fid && !ir::isStdOrigin(importOrigin) && importOrigin != kPreludeBasename);
            const bool stdFile = ir::isStdOrigin(importOrigin); // P47 D19: it names the package's types
            const std::set<std::string> closure = userFile  ? moduleEdges.closureOf(importOrigin)
                                                  : stdFile ? stdModuleClosure(importOrigin) : std::set<std::string>();
            m.stdTypeImports = layout.stdTypeImportsFor(m.moduleNamespace, userFile || stdFile ? &closure : nullptr);
            m.moduleIsStd = ir::isStdOrigin(importOrigin);
        }
        m.originInfo = lib.originInfo;      // P38: off => byte-identical
        // P40 B7: the entry and the prelude file (which follows the entry's directory) route as origin "" — and so
        // does a std file (P42 D21).
        if (lib.originInfo && lib.originBaseDir)
            m.originBaseDir = lib.originBaseDir(importOrigin == kPreludeBasename || ir::isStdOrigin(importOrigin)
                                                    ? std::string() : importOrigin);
        std::vector<std::pair<std::string, std::string>> importProblems; // P43 D13: (imported module, message)
        m.imports = buildImports(importGraph, importOrigin, baseByCanon,
                                 target.backend()->linksWithoutImports(),
                                 target.backend()->crossDirImports(), outDirOf, allNamesByCanon,
                                 fnNamesByCanon, spelledRefs, unboundByCanon, emittedByCanon, externals,
                                 target.backend()->relativeImports(),
                                 importProblems);
        for (const auto& [canon, message] : importProblems) // at the file to rename; once (a file may be emitted twice)
            if (importNamesRefused.insert(message).second)
                diags.error(SourcePos{1, 1, fileIdOfOrigin(canon)}, message + " (target '" + target.backend()->name() + "')");
        // P43 D16 (slice 14, R2): an imported name another binding of this file shares is imported under an alias.
        if (target.backend()->namespaceGranularity() == NamespaceGranularity::File &&
            !target.backend()->linksWithoutImports())
            aliasClashingImports(m, fileIdOfOrigin);
        const std::string label =
            importOrigin.empty() ? std::string("the entry module's output file")
                                 : "output file '" + (baseByCanon.count(importOrigin) ? baseByCanon[importOrigin]
                                                                                      : importOrigin) + "'";
        const std::set<std::string> bareImports = bareImportedNames(m.imports);
        if (!lib.originInfo)
            return finishEmit(target.backend()->emit(m), label, result.sources, diags, &bareImports, &layout,
                              m.moduleNamespace);
        // P38: same as the single-file path, but each emitted FILE gets its own origin list — the caller
        // below stashes it on the matching ModuleFile.
        std::vector<std::array<int, 3>> origins;
        std::string code = finishEmit(target.backend()->emitWithOrigins(m, origins), label, result.sources, diags,
                                      &bareImports, &layout, m.moduleNamespace);
        lastOrigins.clear();
        for (const auto& o : origins) lastOrigins.push_back(OriginRecord{o[0], o[1], o[2]});
        return code;
    };
    auto emitFile = [&](const std::string& fileOrigin) -> std::string {
        std::set<std::string> keep{fileOrigin};
        // The prelude folds into the entry inline UNLESS it's hoisted to its own file (splitPrelude); non-C#
        // targets inline it into every file (preludeEverywhere), each file being its own module scope.
        if ((fileOrigin.empty() && !splitPrelude) || preludeEverywhere) keep.insert(kPreludeOrigin);
        return emitKeep(keep, fileOrigin);
    };

    if (sharedOnly) { // P40 §0 phase 2: the shared prelude alone, pruned to the union across roots
        std::set<std::string> unionReach(sharedOnly->names.begin(), sharedOnly->names.end());
        unionReach.insert(packageKeeps.begin(), packageKeeps.end()); // P47 D19: building the package
        result.code = emitKeep({kPreludeOrigin}, kPreludeBasename, &unionReach);
        result.origins = lastOrigins;
        result.diagnostics = diags.items(); // warnings reach the host on success too (P40 A1)
        result.ok = !diags.hasErrors();     // P43 D15 (finishEmit)
        return result;
    }

    if (many) { // P43 D14(c): per root, the results its own compile gives — every module file emitted once
        if (!splitPrelude && !preludeEverywhere) return result; // each root's own file would hold the prelude
        std::vector<EmitResult> out(many->size());
        std::set<std::string> done; // modules emitted (or the host found produced) for an earlier root of this call
        for (const auto& r : *many) done.insert(r.path); // a root is emitted as a root, never as another's module
        std::map<std::string, ModuleFile> stdFiles; // each std module's file, emitted once (its bytes are the module's)
        for (std::size_t i = 0; i < many->size(); ++i) {
            const RootSource& root = (*many)[i];
            EmitResult& r = out[i];
            bool importsUser = false;
            for (const auto& o : userOrigins) importsUser |= o != root.path && rootClosure[i].count(o) != 0;
            if (!importsUser) { r.compileAlone = true; continue; } // its own compile is the single-file one
            r.targetOptions = fileOptions[root.path];
            r.code = emitFile(root.path);
            r.origins = lastOrigins;
            for (const auto& canon : userOrigins) { // in its own compile's order (userOrigins is sorted)
                if (canon == root.path || !rootClosure[i].count(canon) || externals.count(canon)) continue;
                if (done.count(canon) || (lib.moduleProduced && lib.moduleProduced(canon, baseByCanon[canon]))) {
                    ModuleFile mf{baseByCanon[canon], {}, canon, {}};
                    mf.produced = true;
                    r.modules.push_back(std::move(mf));
                    continue;
                }
                std::string code = emitFile(canon);
                r.modules.push_back({baseByCanon[canon], std::move(code), canon, lastOrigins});
                done.insert(canon);
            }
            for (const auto& canon : stdOrigins) {
                if (!rootClosure[i].count(canon) || externals.count(canon)) continue;
                auto it = stdFiles.find(canon);
                if (it == stdFiles.end()) {
                    std::string code = emitFile(canon);
                    ModuleFile sf{baseByCanon[canon], std::move(code), canon, lastOrigins};
                    sf.stdModule = true;
                    it = stdFiles.emplace(canon, std::move(sf)).first;
                }
                r.modules.push_back(it->second);
            }
            if (splitPrelude) { // the root's reach and linked std modules, for the host's union (compileSharedPrelude)
                const std::set<std::string> reach =
                    preludeReachOf(whole, [&](const std::string& o) { return rootClosure[i].count(o) != 0 && !externals.count(o); });
                r.preludeReach.names.assign(reach.begin(), reach.end());
                for (const auto& mod : rootClosure[i])
                    if (mod.rfind("std.", 0) == 0 && mod != kCoreModuleName) r.preludeReach.stdModules.push_back(mod);
                ModuleFile pf{kPreludeBasename, {}, "", {}}; // its text: the host's compileSharedPrelude, from the union
                pf.sharedPrelude = true;
                r.modules.push_back(std::move(pf));
            }
        }
        if (diags.hasErrors()) return result; // an emitted file refused (finishEmit): each root's own compile says why
        for (std::size_t i = 0; i < many->size(); ++i) {
            if (out[i].compileAlone) continue;
            out[i].sources = result.sources;
            for (const auto& d : diags.items()) { // the warnings of its own closure (none is in the synthetic entry)
                const int f = d.pos.fileId;
                if (f == entryFileId) continue;
                if (f > 0 && f < static_cast<int>(result.sources.files.size()) &&
                    !rootClosure[i].count(result.sources.files[f]))
                    continue;
                out[i].diagnostics.push_back(d);
            }
            out[i].ok = true;
        }
        *manyOut = std::move(out);
        return result;
    }

    result.code = emitFile(""); // the entry file (the CLI names it after the input)
    result.origins = lastOrigins; // P38
    for (const auto& canon : userOrigins) {
        if (externals.count(canon)) continue; // P47: another library's module
        if (lib.moduleProduced && lib.moduleProduced(canon, baseByCanon[canon])) { // P42 R8: the host has it
            ModuleFile mf{baseByCanon[canon], {}, canon, {}};
            mf.produced = true;
            result.modules.push_back(std::move(mf));
            continue;
        }
        std::string code = emitFile(canon);
        result.modules.push_back({baseByCanon[canon], std::move(code), canon, lastOrigins});
    }
    // P42 D21: each std module's shared file holds its WHOLE module (no per-root pruning: its bytes must not depend
    // on the root that wrote it) plus the per-file core prelude its declarations reach. A linked module gets its
    // file even when this root reaches none of it: another root, or host code, may load it.
    for (const auto& canon : stdOrigins) {
        std::string code = emitFile(canon);
        ModuleFile sf{baseByCanon[canon], std::move(code), canon, lastOrigins};
        sf.stdModule = true;
        result.modules.push_back(std::move(sf));
    }
    if (splitPrelude) {
        // P40 §0 / S15: report what this root reaches, and which std modules it links, so a host compiling
        // several roots can build ONE prelude from their union (compileSharedPrelude). The file emitted here
        // is this root's own share — correct on its own, and empty when the root reaches no prelude at all
        // (then no file should exist). The prelude is synthesized runtime text with no `.pg` origin — its
        // lines are hidden, so it stays root-independent (PRD §4.F / SP2).
        const std::set<std::string> reach = wholeReach();
        result.preludeReach.names.assign(reach.begin(), reach.end());
        for (std::size_t fid = 1; fid < result.sources.files.size(); ++fid) {
            const std::string& f = result.sources.files[fid];
            if (f.rfind("std.", 0) == 0 && f != kCoreModuleName) result.preludeReach.stdModules.push_back(f);
        }
        std::sort(result.preludeReach.stdModules.begin(), result.preludeReach.stdModules.end());
        result.preludeReach.stdModules.erase(
            std::unique(result.preludeReach.stdModules.begin(), result.preludeReach.stdModules.end()),
            result.preludeReach.stdModules.end());
        std::string code = reach.empty() ? std::string() : emitKeep({kPreludeOrigin}, kPreludeBasename, &reach);
        ModuleFile pf{kPreludeBasename, std::move(code), "", {}};
        pf.sharedPrelude = true;
        result.modules.push_back(std::move(pf));
    }
    result.diagnostics = diags.items(); // warnings reach the host on success too (P40 A1)
    result.ok = !diags.hasErrors();     // P43 D15: finishEmit refuses a file that prints two declarations as one
    return result;
}

bool isReservedStdBasename(const std::string& basename) {
    return foldBasename(basename).rfind(kStdBasenamePrefix, 0) == 0;
}

EmitResult compile(const std::string& source, const BackendHandle& target, ModuleResolver* resolver, const LibConfig& lib,
                   const std::string& entryPath) {
    return compileImpl(source, target, resolver, lib, entryPath, nullptr);
}

std::vector<EmitResult> compileMany(const std::vector<RootSource>& roots, const BackendHandle& target,
                                    ModuleResolver* resolver, const LibConfig& lib) {
    std::vector<EmitResult> out;
    if (roots.empty() || !target.ok()) return out;
    compileImpl(std::string(), target, resolver, lib, "<roots>", nullptr, &roots, &out);
    return out;
}

EmitResult checkForTargets(const std::string& source, const std::vector<BackendHandle>& targets,
                           ModuleResolver* resolver, const LibConfig& lib, const std::string& entryPath) {
    EmitResult merged;
    merged.ok = true;
    std::set<std::tuple<int, int, int, std::string>> seen;
    bool first = true;
    for (const BackendHandle& t : targets) {
        EmitResult r = compileImpl(source, t, resolver, lib, entryPath, nullptr);
        if (first) { merged.sources = r.sources; first = false; } // the file table is target-independent
        if (!r.ok) merged.ok = false;
        for (auto& d : r.diagnostics)
            if (seen.insert({d.pos.fileId, d.pos.line, d.pos.col, d.message}).second)
                merged.diagnostics.push_back(std::move(d));
    }
    return merged;
}

EmitResult compileSharedPrelude(const BackendHandle& target, const PreludeReach& unionReach, const LibConfig& lib) {
    if (unionReach.names.empty()) { // nothing reached by any root: no prelude file at all
        EmitResult r;
        r.ok = true;
        return r;
    }
    // The std modules the roots linked, re-linked by a source that declares nothing of its own; the core
    // prelude (Option, Error, …) is always linked, and `lib` brings the same ambient modules as the roots.
    std::string synth;
    for (const auto& m : unionReach.stdModules) synth += "import \"" + m + "\"\n";
    LibConfig l = lib;
    l.sharedPrelude = false;
    return compileImpl(synth, target, nullptr, l, std::string(), &unionReach);
}

EmitResult compileStdPackage(const BackendHandle& target, const LibConfig& lib) {
    std::string synth;
    for (const auto& m : Compiler::stdModules()) synth += "import \"" + m + "\"\n";
    LibConfig l = lib;
    l.libs.clear();
    l.sharedPrelude = false;
    l.stdPackage = StdPackage::Build;
    if (target.ok() && !target.backend()->preludePerFile()) { // the std is one prelude: one file
        const PreludeReach every;
        EmitResult r = compileImpl(synth, target, nullptr, l, std::string(), &every);
        if (r.ok) r.modules.push_back({"PolyglotStd", r.code, "", {}});
        r.code.clear();
        return r;
    }
    EmitResult r = compileImpl(synth, target, nullptr, l, std::string(), nullptr);
    r.code.clear(); // the importing file itself
    return r;
}

std::vector<std::string> importSpecifiers(const std::string& source) {
    std::vector<std::string> specs;
    DiagnosticBag diags;
    std::vector<Token> tokens = lex(source, diags);
    if (diags.hasErrors()) return specs;
    CompilationUnit unit = parse(tokens, diags);
    if (diags.hasErrors()) return specs;
    for (const auto& imp : unit.imports)
        if (imp.path.rfind("std.", 0) != 0) specs.push_back(imp.path);
    return specs;
}

EmitResult format(const std::string& source) {
    EmitResult result;
    DiagnosticBag diags;

    std::vector<Token> tokens = lex(source, diags);
    if (diags.hasErrors()) { result.diagnostics = diags.items(); return result; }

    CompilationUnit unit = parse(tokens, diags);
    if (diags.hasErrors()) { result.diagnostics = diags.items(); return result; }

    result.code = printSource(unit);
    result.ok = true;
    return result;
}

AnalysisResult analyze(const std::string& source, ModuleResolver* resolver, const LibConfig& lib,
                       const std::string& entryPath) {
    AnalysisResult result;
    DiagnosticBag diags;

    const std::string entryKey = entryPath.empty() ? "<entry>" : entryPath;
    int entryFileId = result.sources.add(entryKey); // fileId 1 = the entry
    CompilationUnit unit; // a parse error leaves the partial unit here (a lex error leaves it empty)
    if (!parseCached(entryKey, source, entryFileId, diags, unit)) {
        result.diagnostics = diags.items();
        result.unit = std::move(unit);
        return result;
    }

    // The entry file's own decls occupy indices [0, count) in each vector; the front end APPENDS merged
    // std/import/lib decls after them, so this boundary tells the semantic model which symbols are file-local.
    SemanticRequest req;
    req.userFunctions  = unit.functions.size();
    req.userRecords    = unit.records.size();
    req.userClasses    = unit.classes.size();
    req.userInterfaces = unit.interfaces.size();
    req.userEnums      = unit.enums.size();
    req.userUnions     = unit.unions.size();
    req.userExtensions = unit.extensions.size();
    req.userValues     = unit.values.size();

    runFrontEnd(unit, resolver, lib, diags, &result.model, &req, &result.sources); // build model even on check errors
    result.diagnostics = diags.items();
    result.unit = std::move(unit);
    return result;
}

// P43 S1: the phase totals behind `build --timings`.
namespace {
struct PhaseTotals {
    std::atomic<bool> on{false};
    std::mutex mu;
    std::vector<PhaseTiming> rows; // first-run order
};
PhaseTotals& phaseTotals() {
    static PhaseTotals t;
    return t;
}
long long nowNs() {
    return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch())
        .count();
}
} // namespace

void enablePhaseTimings(bool on) { phaseTotals().on.store(on, std::memory_order_relaxed); }

std::vector<PhaseTiming> phaseTimings() {
    PhaseTotals& t = phaseTotals();
    std::lock_guard<std::mutex> lock(t.mu);
    return t.rows;
}

PhaseTimer::PhaseTimer(const char* phase) : phase_(phase) {
    if (phaseTotals().on.load(std::memory_order_relaxed)) startNs_ = nowNs();
}

PhaseTimer::~PhaseTimer() {
    if (startNs_ < 0) return;
    const double seconds = static_cast<double>(nowNs() - startNs_) / 1e9;
    PhaseTotals& t = phaseTotals();
    std::lock_guard<std::mutex> lock(t.mu);
    for (auto& r : t.rows)
        if (r.phase == phase_) { r.seconds += seconds; ++r.count; return; }
    t.rows.push_back(PhaseTiming{phase_, seconds, 1});
}


std::vector<std::string> Compiler::stdModules() {
    std::vector<std::string> names;
    for (const auto& m : STD_MODULES) names.push_back(m.path);
    for (const GeneratedStdModule* g = kGeneratedStdModules; g->path; ++g) names.push_back(g->path);
    return names;
}

} // namespace mintplayer::polyglot
