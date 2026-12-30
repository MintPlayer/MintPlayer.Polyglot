# MintPlayer.Polyglot — Language Specification (v0.1)

> **Status:** Draft v0.1 · 2026-06-28 · P1 deliverable (design-on-paper, no compiler yet).
> Companion to the formal grammar in [`grammar.ebnf`](grammar.ebnf) and the sample programs in
> [`samples/`](samples/). Coming from another language? Side-by-side construct maps:
> [`for-csharp-devs.md`](for-csharp-devs.md) · [`for-typescript-devs.md`](for-typescript-devs.md). The PRD's §3 support/refuse contract ([`../prd/POLYGLOT_PRD.md`](../prd/POLYGLOT_PRD.md))
> is the law this language is shaped to; every feature below names how it lowers to **both** C# and
> TypeScript, and every §3.B refusal is *absent from the grammar entirely* rather than parsed-then-rejected.

This document is meant to be **reviewed and argued with**, not treated as final. Where a decision could
have gone another way, the rationale is stated so the alternative can be reconsidered (PRD §4.3 ethos).

---

## 1. Design goals for the surface syntax

1. **Lower cleanly to both targets.** Every construct must have an obvious, idiomatic emission in *both*
   C# and TypeScript. If a feature is natural in one and tortured in the other, it does not belong in v0.1.
   This single rule kills more would-be features than any other.
2. **One way to say each thing.** The transpilers that died drowned in surface area. v0.1 picks *one*
   spelling per concept (one loop-over-sequence form, one nullable form, one data-type form per mutability).
3. **Modern, postfix-typed, brace-delimited.** `name: Type`, `{ }` blocks. Familiar to anyone who knows
   TypeScript, Kotlin, Swift, or Rust; trivially printable to C# and TS.
4. **Faithful-by-default, never silently relaxed.** Where the two runtimes differ (§3.C), the default is
   the faithful behaviour and the relaxation is opt-in and documented (§9).
5. **The refused list is unspeakable.** No `lock`, `unsafe`, pointer types, `decimal`, `dynamic`, or
   finalizers exist in the grammar. You cannot write them, so you cannot be miscompiled by them (§10).

---

## 2. Lexical structure

| Element | Form | Notes |
|---|---|---|
| Line comment | `// …` | trivia — kept by the lexer for readable output (P2) |
| Block comment | `/* … */` | nesting allowed |
| Identifier | `[A-Za-z_][A-Za-z0-9_]*` | may not contain `__` (two underscores) anywhere: that spelling belongs to compiler-generated names — lowering and emitter temporaries (`__c0`, `__opt1`), the std primitives (`__pg…`) and overload signature names (`parse__string`) — so a user name can never collide with one (*identifier '__c0' contains '__', which is reserved for compiler-generated names*) |
| Int literal | `42`, `0xFF`, `0b1010`, `1_000`, `42i64`, `255u8` | default type `i32`; `_` separators allowed |
| Float literal | `3.14`, `1e-9`, `2.0f`, `64f` | default type `f64`; suffix `f`/`f32` = `f32`, `d`/`f64` = `f64` |
| Bool | `true`, `false` | |
| Char | `'a'`, `'\n'`, `'\u{E9}'` | exactly one UTF-16 code unit (§8): empty, multi-character and astral char literals are errors |
| String | `"…"`, `"hi ${name}!"` | interpolation with `${ expr }`; UTF-16 (§8) |
| Escapes | `\n` `\t` `\r` `\0` `\\` `\"` `\'` `\$` `\u{1F600}` | the complete set, shared by strings and chars. `\$` is a literal `$` (`"\${x}"` is the text `${x}`). `\u{…}` takes 1–6 hex digits, ≤ `10FFFF`, never a surrogate. Any other escape — `\q`, `\uXXXX`, `\xHH` — is an error at the backslash. Literals must be well-formed UTF-8. |
| Null | `null` | only assignable to a nullable type `T?` (§4.3) |

Statements are **newline-terminated**; `;` is an **optional separator**, needed only to place several
statements on one line (`a = 1; b = 2`). The sample programs omit it. Blocks `{ }` need no trailing `;`.
A call's `(` and a subscript's `[` must start on the **same line** as the expression they apply to: a line that
begins with `(` or `[` starts a new statement, never a continuation of the previous one (so
`((x: i32) => print(x))(8)` on its own line is an immediately-invoked lambda, not a call on the line above).
An expression continues onto the next line after a token that cannot end it (a binary operator, `,`, an open
`(`/`[`), and a line that begins with `.` or `?.` continues a member chain.
The lexer is trivia-bearing (it keeps comments and spacing) so backends can reproduce author intent in
the output.

**Keywords** (P43 D6, #92): `fn let var const class record interface enum union extension import constructor
operator expect actual extern abstract open override sealed static private async await if else while do for in
return break continue yield match use try catch finally throw when with this super true false null`. A keyword is
a valid name **wherever a name is the only possible meaning**: after `.` (`file.open()`, `x.in`) and as the name
of a member, field or enum case (`fn open()`, `var in: i32`, `enum Mode { open, closed }`). Everywhere a name is
bound — a parameter, a local, a top-level declaration — it stays reserved (*'actual' is a reserved word*). Each
target escapes a keyword-named member its own way (C# `@in`, Python `in_`). `from` and `as` are contextual and never
reserved (§11).

---

## 3. Primitive types

| Polyglot | C# | TypeScript | Notes |
|---|---|---|---|
| `i8 i16 i32 i64` | `sbyte short int long` | `number` / `bigint` | `i64` → **`bigint`** in TS (§9); `i32` masked (§9) |
| `u8 u16 u32 u64` | `byte ushort uint ulong` | `number` / `bigint` | `u64` → `bigint` in TS |
| `i53` | `long` | `number` | **checked**, ±(2⁵³−1): a result outside the range throws (P42 R7, below); Python/PHP `int` |
| `i128` | `System.Int128` (**.NET 7+**) | `bigint` | **checked**, ±(2¹²⁷−1): a result outside the range throws (P45, below); Python `int`, PHP `int` or decimal text |
| `f32` | `float` | `number` | arithmetic runs in double precision outside C#; an `(f32)` cast rounds (below, §9) |
| `f64` | `double` | `number` | the default float |
| `bool` | `bool` | `boolean` | |
| `char` | `char` | `number` (UTF-16 code unit) | a single UTF-16 code unit (§8) |
| `string` | `string` | `string` | UTF-16 on both targets (§8) |
| `unit` | `void` | `void` | the "no meaningful value" type; a function with no `: T` returns `unit` |

There is **no `decimal`** and **no machine-pointer type** — both are on the refused list (§10). Integer
default is `i32`; float-literal default is `f64`.

**Numeric conversions use a cast `(T)value`** — there are no `toI64()`/`toU32()`/… conversion methods
(they would be a combinatorial swamp). **Lossless widenings are implicit**: a narrower value flowing into
a wider slot (assignment, call argument, return, mixed-width arithmetic) is converted automatically —
`i8→i16→i32→i64`, `u8→u16→u32→u64`, `i32→f64`, `f32→f64`, and for the checked `i53` `i8`…`i32`/`u8`…`u32` → `i53`
→ `i64` and `i53→f64` — into a nullable wider slot too (`let x: i64? = a`
with an `i32 a`; P40 review r6: TS held a number where a bigint was declared), where a narrowing value equally
needs its cast (`i64` into `i32?`). **Everything else needs an explicit cast**:
narrowing (`(i32)big`), lossy widening (`(f64)someI64` — loses precision past 2⁵³), and sign changes
(`(u32)signed`). `(prim)` before any expression is a cast (`(i32)-x`); `(Name)` is one when a name, a literal,
`this`, `super`, `~` or `await` follows on the same line (`(Color)n`) or another cast does (`(Color)(i32)x`) — so
`(f)(x)` stays a call and `(x) is Foo` a test (P43 D6). A narrow integer cast applies to the whole
operand on every target (C# `(short)(c ? 1 : 0)`, P43 D2). A cast never fails silently and never miscompiles; it truncates toward zero (float→int)
and wraps (narrowing) exactly as .NET does, mirrored on the JS side (`BigInt`/`Number`/`Math.trunc`/masking).
**A cast the author writes always happens (P45, issue #112).** `(f32)x` rounds to the nearest `f32` on every target,
also when `x` already has the type `f32`: `f32` arithmetic runs in double precision on TS, Python and PHP, so `(f32)(a * b)`
is how a program asks for the C# result of one operation. An `i64` or `u64` cast to `f32` rounds once, straight from the
integer; going through `f64` first would round twice and can give a neighbour. A cast that the compiler inserts for a
lossless widening changes no value.
Converting `string`↔number is **not** a cast — text parsing can fail (and C# can't cast `string`→`int`),
so it is a fallible **static method on the type**: `i32.parse(s)` / `f64.parse(s)` (throwing an `Error`) and
`i32.tryParse(s): i32?` / `f64.tryParse(s): f64?` (absent instead), on every integer and float scalar. A std
API (§7/P7), separate from casts. Both accept **one strict grammar on every target**, checked in std.core's
own `.pg` before any native parser runs:
- an integer (`i8`…`u64`): `[+-]?[0-9]+` whose value is in the type's range (`"007"`, `"+7"` and `"-0"` are
  fine; `u8.parse("-0")` is `0`);
- a float (`f32`, `f64`): `[+-]?(digits[.digits*] | .digits)([eE][+-]?digits)?`; a value too large reads as
  an infinity.

Nothing else is a number: no surrounding whitespace, no `_` separators, no `0x`/octal prefix, no `NaN` /
`Infinity`, no empty string, no non-ASCII digits. `"12a"`, `"1e3"` and `"2147483648"` all make
`i32.parse` throw `Error("i32.parse: '12a' is not a valid i32")` and `i32.tryParse` return `null`, identically
on C#, TS, Python and PHP (std.strings' `s.toI32()` is `i32.parse(s)`). Parsing is culture-free (§8).

**Hex text and bit casts (P42 R1).** Every integer scalar also has `x.toHex(minWidth = 0)` and the static
`parseHex(s)` / `tryParseHex(s)`, written in std.core's `.pg`, so the four targets agree:
- `toHex` is .NET's `ToString("X<n>")`: uppercase, the two's complement at the type's width (`(i8)(-1)` is
  `FF`, `-1` is `FFFFFFFF`), padded with zeros to `minWidth` and never truncated;
- `parseHex` is .NET's `NumberStyles.HexNumber` without its whitespace: `[0-9A-Fa-f]+`, any number of leading
  zeros, at most width/4 significant digits, the bits read at the width (`i8.parseHex("80")` is `-128`).
  Anything else, including a `0x` prefix or a sign, throws `Error("i32.parseHex: '0x1F' is not a valid i32
  hex number")`, and `tryParseHex` returns `null`.
- `i53` text is at 64 bits, like .NET's `long`: `(-1).toHex()` on an `i53` is `FFFFFFFFFFFFFFFF`, and `parseHex`
  reads 64 bits and refuses a value outside ±(2⁵³−1).

**The checked `i53` (P42 R7).** An integer of ±(2⁵³−1) that is a plain `number` on TS, so it is exact there without
`bigint` and fast as a `Map` key. It is a checked integer type (`i128`, below, is the other): instead of wrapping (§9), every result
outside the range, and every cast into `i53` from a value outside it, throws an `Error` whose text is .NET's
`"Arithmetic operation resulted in an overflow."` on all four targets.
- Operators: `+ - * / %`, unary `-`, comparisons, and the compound forms (`h += d` is checked like `h = h + d`).
  `/` truncates toward zero and `%` takes the dividend's sign, as for the other integers.
- Casts: `i53` widens implicitly from `i8`…`i32`/`u8`…`u32` and into `i64` and `f64` (all exact). Into `i53`, a cast
  from `i64` or `u64` is range-checked, and a cast from `f64` throws for a NaN, an infinity or a value at or past
  ±2⁵³ and truncates toward zero otherwise. Out of `i53`, a narrowing cast wraps as the other narrowings do
  (`(i32)x`), and `(u64)` of a negative value is its 64-bit two's complement.
- **Bitwise operators and shifts are refused on `i53`** (*"'&' is not supported on 'i53', a checked integer type
  (…); cast to 'i64' or 'u64' for bit operations"*): on JS numbers they act on 32 bits.
- `i53` is an `IMapKey`, so it keys a `Map` or a `Set`.
- **There is no `unchecked`** (P45 D11): out of range, a JS number rounds where C# and Python stay exact. In a hot line whose
  operands are known to be small, compute in `f64` and cast once, which prints one check instead of one per operator:
  `(i53)(((f64)cx + 33554432.0) * 67108864.0 + ((f64)cy + 33554432.0))`. Every intermediate must stay within ±2⁵³, or the result
  is rounded without an error.
- A plugin declares the check in `spec.checkInt` (`docs/plugin-authoring.md`); one without it is refused at load.

**The checked `i128` (P45, issue #111).** An integer of ±(2¹²⁷−1), exact on every target, for the product of two `i64`
values and sums of such products. `Math.bigMul(a: i64, b: i64): i128` is that product and never overflows. The range is
symmetric, so `-x` always fits. It is checked as `i53` is, with the same `Error` text.
- Every integer type widens into it implicitly, `u64` included. Literals go up to 2¹²⁷−1 (`170…727i128`, or without a
  suffix where an `i128` is expected).
- Operators: those of `i53`. The bitwise operators and shifts are refused.
- Casts: into `i128`, a float truncates toward zero, and a NaN, an infinity or a value at or past ±2¹²⁷ throws. Out of it,
  a cast to an `i64`, `u64` or narrower type keeps the low bits, a cast to `i53` is checked, and `(f64)` rounds to nearest.
- `i128.parse` and `i128.tryParse` read decimal text. There is no `toHex` or `parseHex` on it.
- It is an `IMapKey`, and `std.sequences` has the numeric operations for it.
- **Refused, each with a message that names the alternative:** a literal pattern in `match`, a parameter default and a `for`
  range (C#'s `Int128` has no constants); a cast to `f32` (.NET rounds it twice; cast to `f64` first); and a type argument
  for `INumber`, so `Math.min`, `max`, `abs`, `sign` and `clamp` (PHP's own functions would compare a large one as a float).
- **Cost:** C# and Python use native integers, and TS a `bigint`. PHP holds an `int` while the value fits and decimal text above
  that, without GMP or bcmath: a small addition takes about 0.1 µs, a large multiplication 4 µs and a large division 0.3 ms.

`f32.toBits(x): i32`, `f32.fromBits(b)`, `f64.toBits(x): i64` and `f64.fromBits(b)` reinterpret the IEEE-754
bits (.NET's `BitConverter.SingleToInt32Bits` and friends). They are exact for every non-NaN value, ±0 and
the infinities included; a NaN stays a NaN, but its payload is target-defined (§9).

Converting `char`→number is **not** a cast either — a char is a native char only on C# but a
one-character string on TS/Python/PHP, so `(i32)c` cannot be honored uniformly (it printed 65 on C#, 0 on
TS/PHP, and dropped the cast on Python before it was refused — issue #34). The portable ordinal accessor
is **`s.codePointAt(i): i32`** in `std.strings` — the code point starting at UTF-16 unit `i` (a pair's high
half yields the whole code point, a lone surrogate its own unit), identical on all four targets (§8).

---

## 4. Declarations & types

### 4.1 Variables and constants

```pg
let x = 41          // immutable binding, type inferred (i32)
let y: f64 = 1.5    // immutable, explicit type
var count = 0       // mutable
const Width: f32 = 620f   // compile-time constant (module- or type-level)
```

`let` → cannot be reassigned (C# `var` + no reassignment / TS `const`); `var` → mutable (C# `var` /
TS `let`). `const` is a true compile-time scalar constant.

The type annotation is **optional when the initializer determines the type** (`let x = 41`, `let e = [1,2,3]`,
`var d = List<i32>()`) and **required when it does not**. An *un-inferable* initializer — an empty list
literal `[]`, a bare `null`, or a lambda with un-annotated parameters (also as an arm of an `if`/`match`
initializer, P40 review r7) — conveys no type for the compiler to reconstruct, so it must be annotated. When
every lambda arm of such an `if`/`match` is typed, the local takes the arms' function type as its declared type
(C# has no common type for lambda arms on `var`); otherwise it is a compile error (rather than a silent per-target
guess). This is the same discipline Swift and Go enforce, and it guarantees every target is handed a
concrete type:

```pg
var d: List<i32> = []      // required: `[]` alone has no element type
var x: Node? = null        // required: bare `null` has no underlying type
let e = [1, 2, 3]          // fine: element type inferred from the members
```

`let` and `const` may also appear at **module scope** (top-level). A top-level `const` is a compile-time
scalar; a top-level `let` is an immutable binding initialized at module-init time and may hold an aggregate
(→ C# `static readonly` / TS module-level `const`). A **list literal** `[a, b, c]` builds a `List<T>`
(→ C# collection expression `[…]` / TS array `[…]`):

```pg
let catalog: List<i32> = [ 16, 22, 30, 40 ]   // module-level immutable list
```

**Arrays vs lists.** There are two sequence types, split by whether the size can change:

| Source | Semantics | C# | TypeScript | Python | PHP |
|---|---|---|---|---|---|
| `T[]` (array) | fixed-size: element get/set, `.count`; **no** add/remove | `T[]` | `T[]` | `list` | `array` |
| `List<T>` (list) | growable: `.add` / `.removeAt` / … | `List<T>` | `T[]` | `list` | `array` |

Both spell a **JavaScript array** on the TS target (a JS array already has push/pop/splice), so a `T[]` and a
`List<T>` are indistinguishable at runtime there; on C# the array stays a distinct `T[]`. `T[]` is surface
sugar for the core `Array<T>` type (no import); the fixed-size contract is enforced by the type checker
(`a.add(…)` on a `T[]` is a compile error). A list literal takes the type of its declared slot, so
`var a: i32[] = [1, 2, 3]` is an array while `var xs: List<i32> = [1, 2, 3]` is a list. A collection of a
**union** element composes safely on every target — e.g. `Node?[]` is C# `Node?[]` and TS `(Node | null)[]`
(the union is parenthesized so the postfix `[]` binds correctly).

**An index outside `0..count` throws (P45, issue #113)**, for reads and writes of a `List<T>` or a `T[]`, on every target.
There is no index from the end, and a write never grows a list. The message is .NET's own: for a list *"Index was out of
range. Must be non-negative and less than the size of the collection. (Parameter 'index')"*, for an array *"Index was
outside the bounds of the array."* A store checks after its value has been computed, as C# does.

**The members of `List<T>`** (P45, issue #111), next to `add`, `clear`, `removeAll` and `count`:

| Member | Result |
|---|---|
| `insert(index, item)` | `index` may equal `count` |
| `removeAt(index)` | |
| `removeLast(): T` | the removed item; throws `Error("removeLast: the list is empty")` |
| `removeRange(start, count)` | |
| `addAll(items)` | reads the count first, so `xs.addAll(xs)` doubles the list |
| `List.filled(n, value)` | a new list of `n` slots that all hold `value`: one class instance is shared by every slot |

- A bad index or count is an `Error` with one text on every target, such as `"removeAt: index 5 is out of range for length 3"`.
  On C# it is a `System.Exception`, not an `ArgumentOutOfRangeException`.
- **Cost:** `removeLast` is O(1), except on PHP, where every removal copies the list: O(n).

**Maps.** `std.collections` also declares an insertion-ordered dictionary (P40 B4):

```pg
extern class Map<K: IMapKey, V> {
  constructor()
  let count: i32
  fn get(key: K): V?       // null when absent
  fn set(key: K, value: V) // re-setting a key keeps its position; remove + set moves it to the end
  fn has(key: K): bool
  fn remove(key: K): bool  // true when the key was present
  fn keys(): List<K>       // a SNAPSHOT, in insertion order
  fn values(): List<V>     // a SNAPSHOT, in insertion order
}
```

| | C# | TypeScript | Python | PHP |
|---|---|---|---|---|
| `Map<K, V>` | `OrderedDictionary<K, V>` (**.NET 9+**) | `Map<K, V>` | `dict` | `\ArrayObject` (string keys stored as `"s".$k`) |

- **Keys** are `string` or an integer scalar (`i8`..`u64`) — the `IMapKey` marker bound, which C# spells
  `where K : notnull` and the other targets erase. Refused, each with its reason: floats (NaN, `-0.0`),
  `bool` (Python's `True == 1`, PHP's 0/1 coercion), `char` (a string on three targets, an integral type on
  C#), records (no target hashes them structurally), classes/interfaces (identity is not a PHP array key),
  nullable keys, and anything else (enums, collections).
- **`V` must not be nullable**: `get` returns `V?`, so a stored null would read as an absent key. Test presence
  with `has`. (The rule is general: an extern class with a member typed `T?` refuses a nullable `T`.)
- **A `Map` is not directly `for`-iterable** — the natives yield keys, pairs or values, and mutation while
  iterating differs on every target. Iterate `m.keys()` or `m.values()`; they are copies, so mutating the map
  inside the loop is safe and not observed by it. The same holds for `Set` and `Queue`: iterate `s.toList()`
  (§5, *What `for` iterates*).
- **Costs:** `remove` is O(n) on C# (`OrderedDictionary` shifts its entry array) and O(1) elsewhere;
  `keys()`/`values()` copy, O(n). The PHP target keeps string keys prefixed so `"10"` never becomes the
  integer `10` (a bare PHP array coerces numeric strings), and decodes them in `keys()`.

**`HashMap<K, V>`** (P45, issue #111) is the map without an order: `count`, `get`, `set`, `has`, `remove` and `clear`, each O(1)
on every target, with `Map`'s keys and `Map`'s rule for `V`. It is a `Dictionary<K, V>` on C#; the other targets use what they
use for `Map`. The targets would enumerate it in different orders, so it has no `keys()`, no `values()` and no `for`. Use `Map`
where the order matters, and `HashMap` where C# removes from a large map.

**Sets and queues.** `std.collections` also declares two `.pg` classes (P42 R6, D14), written once and emitted
from the std collections file on TS, Python and PHP (§11):

```pg
class Set<T: IMapKey> {          // over Map<T, bool>: Map's key rule and insertion order
  let count: i32
  fn add(item: T): bool          // false when already present (its position is kept)
  fn has(item: T): bool
  fn remove(item: T): bool       // true when it was present; a later add puts it last
  fn clear()
  fn toList(): List<T>           // a SNAPSHOT, in insertion order
}
class Queue<T> {                 // over List<T> with a head index, compacted when the head passes half the list
  let count: i32
  fn isEmpty(): bool
  fn enqueue(item: T)
  fn dequeue(): T?               // null when empty
  fn peek(): T?                  // null when empty
  fn clear()
  fn toList(): List<T>           // a SNAPSHOT, front first
}
```

- `Set` equality is the key's own `==`, and `IMapKey` admits only `string` and the integer scalars, so it agrees
  on every target (PHP `==` is emitted as `===`). A `Queue<T>` element is any type; it is never compared.
- `dequeue`/`peek` return `null` on an empty queue, so a `Queue<T?>` cannot tell a stored null from empty; test
  `isEmpty()` first.
- The names `Set` and `Queue` belong to the std library. A program that imports `std.collections` (directly,
  or through `std.strings` or `std.sequences`, which import it) and also declares a type `Set` or `Queue` gets
  the shared-namespace duplicate diagnostic (§11). A `--lib`-linked std.collections yields to a user declaration
  of the same name, and so does every lib declaration that mentions the yielded type: a user `record List`
  drops the lib `Set` and `Queue` too, since they are built over `List`.

### 4.2 The two aggregate kinds — `class` and `record`

v0.1 deliberately offers exactly two ways to group data, split by **mutability**, because that split is
what makes value-vs-reference identity *unobservable across targets*:

| Kind | Semantics | Equality | C# | TypeScript |
|---|---|---|---|---|
| `class` | reference identity, **may be mutable** | reference (`==` is identity) | `class` | `class` |
| `record` | **immutable** value data | **structural** (`==` compares fields) | `record` | `class` w/ `readonly` fields + generated `equals()`/`with()` |

> **Why only these two (the key design call):** A *mutable value type* (C# `struct`) is the one construct
> that genuinely diverges — C# copies it on assignment, TS would alias it. So v0.1 **refuses mutable value
> types**. A `record` is immutable, which makes "did we copy or alias?" *unobservable* — TS can back it
> with a shared reference and still behave like a C# value, because nothing can mutate it. Mutable data is
> a `class` (reference identity, which both targets express identically). This is the cleanest scope line
> that keeps equality and identity faithful on both sides. `struct` may return post-v0.1 if a real need
> appears; it is intentionally out now.

```pg
class Account {            // mutable, reference identity
  let id: string           // set once in the constructor
  var balance: f64

  constructor(id: string, balance: f64) {
    this.id = id
    this.balance = balance
  }

  fn deposit(amount: f64) { this.balance += amount }
}

record Vec2(x: f64, y: f64) {       // immutable, structural equality
  operator fn plus(o: Vec2): Vec2 => Vec2(this.x + o.x, this.y + o.y)
}

let a = Vec2(1.0, 2.0)
let b = a with { x = 9.0 }          // copy with one field changed -> Vec2(9.0, 2.0)
let same = (a == Vec2(1.0, 2.0))    // true: structural equality
```

`record` copies use a `with { field = … }` expression (C# `with`; TS a generated `with()` method).

**One constructor per class or record** (P42 D12). A second `constructor` is refused at its declaration, naming
the first one's line (*a class has at most one constructor (line N); use default parameters, or a named
`static fn` factory*). Overloads become default parameters (an object default is `T? = null` plus `??` in the
body) or a named factory:

```pg
class Line : Entity {
  var start: XYZ
  var end: XYZ
  constructor(start: XYZ? = null, end: XYZ? = null) {
    super()
    this.start = start ?? XYZ.zero
    this.end = end ?? XYZ.zero
  }
  static fn fromPoints(a: XY, b: XY): Line => Line(XYZ(a.x, a.y, 0.0), XYZ(b.x, b.y, 0.0))
}
```

A record's body holds **methods, operators and computed properties only** (and `static fn`s). Its state is
its positional fields — they alone take part in equality, hashing and `with` on every target — so a body
field, static or not, is refused (*record 'P' declares a body field 'twice'*): make it a positional field
(with a default) or a computed property; a constant belongs in a module-level `let`/`const`. A positional
field's default is filled in at every construction that omits it (`record P(x: i32, y: i32 = 5)`: `P(1)` is
`P(1, 5)` on every target — P40 review r5); defaults follow the same constant rule as parameter defaults (§5).

### 4.3 Nullability

Types are **non-null by default**. A trailing `?` makes a type nullable; `null` is only assignable there.

```pg
let maybe: i32? = null
let n = maybe ?? 0          // ?? coalescing  (C# ??, TS ??)
let len = name?.length      // ?. null-safe access (C# ?., TS ?.)
let forced = maybe!         // ! null-assert: T? -> T (throws if null)
```

The compiler normalizes `null`/`undefined` to a single notion of "absent" (PRD §3.C): the TS backend
emits and tests against `null` consistently and never lets `undefined` leak into Polyglot semantics.

**`x!` is a checked assertion on every target** (P40 A4). On a nullable operand it yields the value, or
throws an `Error` whose message names the source site — `null-assert failed (m.pg:L:C)`, identical on
all four targets (C# `NullReferenceException`, TS/Python `TypeError`, PHP `UnexpectedValueException`; a
`catch (e: Error)` catches all of them). The operand is evaluated once and the form is valid as an
assignment target (`box.next!.v += 1`). On a non-nullable operand `!` is a no-op. On an optional generic
(`T?` where `T` is a type parameter, i.e. `Option<T>`), `opt!` unwraps `Some` and throws the same error
on `None`.

**Nullable operands.** Every target treats null differently in arithmetic, comparison, concatenation and
stringification, so a maybe-null value must be handled before it is used:

- A nullable operand to any operator except `==`, `!=` and `??` is an error (*'+' operand of type
  'string?' may be null; supply a fallback with '??' or assert with '!'*). That includes unary operators,
  `&&`/`||`, a `bool?` condition (`if`, `while`, `when`) and a compound assignment (`n += 1` on `i32?`).
- A nullable value in an interpolation hole (`"${n}"`) or passed to `print` is an error.
- `string + T` with a type parameter `T` is an error — interpolate instead (like `string + i32`).
- `.member` / `.method()` on a nullable receiver is an error — use `?.`, narrow it, or assert with `!`.
- An if-expression with a `null` branch is nullable: `if c { 1 } else { null }` is `i32?`.
- A maybe-null value flowing into a non-null slot — a return, an initializer, an argument, an assignment,
  a field — is an error (*cannot convert 'i32?' to 'i32' … the value may be null*), including `null` itself
  and `a ?? b` whose fallback `b` is nullable (P40 review r4). A narrowed local converts. Every slot is held
  to the same rule (P40 review r5): each **arm** of a `match`/`if` value converts on its own (a match's type
  joins its arms — nullable if any arm is, numeric arms widen), a `yield`ed value converts into the
  iterator's element type, a record `with` override into its field, an index into `i32` (a user indexer:
  its `get` parameters), and a tuple literal element by element.
- **Type arguments must match exactly** (generic types are invariant): a `List<i32?>` is not a `List<i32>`
  (C# CS0029), nor a `Box<string?>` a `Box<string>`. An `Iterable<T>` target reads only, so it judges just the
  element's nullability (`List<i32?>` into `Iterable<i32>` is refused). A tuple value's elements follow the
  slot rule.
- A **type-parameter slot** `T` may be instantiated with a non-null type, so `null`, a maybe-null value or a
  `T?` (an `Option<T>` there, §4.4) cannot go into it (`x: T = null`, `fn f<T>(): T => null`) — declare it `T?`.
- A **lambda** flowing into a function type must take exactly its parameters: the same arity, and each
  annotated parameter exactly the slot's type (`(x: i32) => …` where `(i32?) => i32` is expected is refused —
  C# CS1661). An unannotated parameter takes the slot's type.
- `recv?.m(args)` on a maybe-null receiver — a method, a std member (`s?.len()`, `m.get(a)?.get(b)`), an
  extension, a function-typed field (`h?.f(5)`) — calls only when `recv` is present and yields `T?` (so
  `let w: i32 = r?.val()` is refused); the receiver is evaluated once. As a statement (`r?.run()`) it is an
  `if`. On a receiver that cannot be null `?.` is a plain call. A `?.` read is `null` when absent on every
  target (TS's `undefined` is normalized), so `b?.n == null` agrees. Chaining is explicit: `a?.b()?.c` (a
  `.c` on the nullable `a?.b()` is the nullable-receiver error, unlike C#'s whole-chain short-circuit).
- `t ??= v` assigns `v` only when `t` is null; `t` must be able to be null (a non-null or narrowed target is
  refused, like `??`), `v` converts into `t`'s type, and a target without a native `??=` (Python) evaluates
  it as `if t == null { t = v }` with `t`'s receiver evaluated once.
- A nullable **function** type `(() => unit)?` is spelled nullable on the typed targets (C# `Action?`, TS
  `(() => void) | null`); a narrowed function-valued local or parameter is callable (`if cb != null { cb() }`).

**Null flow-narrowing.** A nullable **local or parameter** is non-null where a test proves it:

```pg
fn len(s: string?, t: string?): i32 {
  if s == null { return 0 }           // early exit: `s` is string for the rest of the block
  if t != null && t.len() > 3 { … }   // `&&`: the right operand sees `t` as string
  return if t != null { s.len() + t.len() } else { s.len() }
}
```

Narrowing applies after `if x != null` (the then-branch), `if x == null` (the else-branch), an `if`
whose branch always exits (`return`/`throw`/`break`/`continue` — the rest of the enclosing block),
`x != null && …`, `x == null || …`, and `while x != null` (the loop body). It ends at the end of that
region and at any assignment to the variable; a loop that assigns the variable is never narrowed inside
it, a lambda body never sees an outer narrowing, and a `var` that some lambda assigns is never narrowed.
A test **inside** a lambda narrows a captured parameter, `let` or (lambda-unassigned) `var` for the rest of
that lambda body, exactly as in a function body (P40 review r5) — a lambda runs synchronously, so nothing
outside it can reassign the variable between the test and the read.
**Fields and other expressions are not narrowed** — any call between the test and the read may reassign a
field — so `if this.name != null { shout(this.name) }` is refused with that rule named: read it into a local
(`let v = this.name`, then test `v`), or use `!`. `!` on a narrowed variable is allowed and is a no-op.
The narrowing is the language's, not a target checker's: tsc narrows `let t: T | null = null` to `null` until an
assignment it can see, so TS writes a `null` initializer as `null as T | null` (P40 review r6; manifest
`localNullInit`). For the same reason, a read compared with a literal or `null` that a call can change is written
`(c.code as number) === 100` on TS. That covers a `var` field, a static `var`, a computed property, an element, a
std-bound read, and a variable some lambda assigns. tsc otherwise narrowed the read to the literal and kept that
narrowing across the call, so a second compare (`c.code == 200`) was TS2367 on valid code (P44, issue #104; manifest
`widenComparedRead`). A generic `T?` (an `Option`, §4.4) compared with `null` is a presence test (`match o { Some(_) =>
…, None => … }`), never a conversion to the native `T?` (which has no type for an unconstrained C# `T`: CS8506).

### 4.4 Interfaces, inheritance, generics

```pg
interface Comparable<T> { fn compareTo(other: T): i32; }

open class Shape { open fn area(): f64 => 0.0 }
class Disk : Shape { 
  let r: f64
  constructor(r: f64) { this.r = r }
  override fn area(): f64 => 3.141592653589793 * this.r * this.r
}

fn maxOf<T: Comparable<T>>(a: T, b: T): T => if a.compareTo(b) >= 0 { a } else { b }
```

A class has **at most one base class** and any number of interfaces, all after the `:` (C# and TS both
allow this shape; single implementation inheritance keeps lowering trivial). Methods are non-virtual unless
marked `open` (→ C# `virtual`; TS is structurally virtual anyway). **`override` follows C# conventions**:
it marks only an override of an `open`/`abstract` **base-class** member — implementing an interface method
takes **no** `override`, and writing one there is an error (as is `override` with no base-class member).

**Construction runs the whole base chain** (P40 review r4) on every target: a subclass constructor calls
the base constructor whether or not it writes `super(…)` (an omitted call is `super()`), and a subclass with
no constructor still runs it — including a base whose only constructor work is a field initializer. When the
base constructor takes arguments, the subclass must declare a constructor that writes `super(…)`, and
`super(…)` must be its **first statement** (P40 review r5): nothing may run before the base constructor
(C# `: base(…)` cannot see a local, and the other targets would silently run a statement written first after
it) — compute the arguments inline or in a `static fn`. An inherited field is therefore assigned before the
subclass constructor's first statement and may be read there (`super(); this.y = this.x + 10`). A subclass's
own field initializers run **after** the base constructor on every target (C# natively runs them before it, so
the C# plugin assigns a subclass's non-literal initializers in its constructor, right after the base call).

A constructor of a class that **can be subclassed** — `open` or `abstract`, or the base of some class in the
program — may **not** call an overridable (`open`, `abstract` or `override`) method on the object under
construction: a subclass override would run before the subclass's own fields are initialized (C# reads
defaults, TS `undefined`, Python raises `AttributeError`). Since P40 review r6 this is a **local rule** on what
the object may do while it is under construction, rather than a search for the paths that reach an override.
In such a constructor, `this` — or a value derived from it: an alias (`let me = this`), a lambda that captures
it, a local holding one, an own field that some body assigns one — may only:
- read or assign its **own fields**, store a derived lambda into its own field (a callback set in a constructor),
  or bind one to a local;
- call its own **non-open** methods, computed properties (getters and setters), indexers and extensions — whose
  bodies follow the same rule, transitively;
- run a derived lambda whose body is known: one invoked in place, or called through the local or parameter
  bound to it (its body follows the rule);
- be passed as an argument to a callee whose body is **statically known** — a free function, a static method,
  another class's constructor, another object's **non-open** method, an extension, a lambda — where the
  parameter that receives it obeys this same rule (so nothing holds the object once the call returns).

Everything else is refused, naming the use: calling an `open`/`abstract`/`override` member on it (*… calls the
overridable method 'describe' on 'this' (through 'show')*); passing it where the body that runs is chosen at run
time or is not a `.pg` body (an interface or open method, a std/extern member such as `List.add`, a function
value — *… passes 'this' as an argument to 'accept', whose body is not known here*); putting it into a
collection, tuple, record or another object, storing it in another object or a module value (also inside a
callee: *… stores 'this' (as 'p') in another object (through 'Probe')*), returning it, using it as an operand;
and calling an own function-typed field that may hold a lambda capturing it (*… calls the field 'cb' (it may
hold a lambda that captures 'this')*). A field "may hold" one when **any** value the construction stores into it
— on any path the rule follows: an alias (`this.cb = () => me.describe()`), a local lambda (`this.cb = () =>
f()`), or a non-open method's parameter (`this.setCb(() => this.describe())`), in this class's constructors or
its bases' — is derived from the object (P40 review r7); storing it stays legal, only the call is refused, and a
field that only ever holds a non-capturing lambda may be called. Calling a **function-typed computed property**
runs the function value its getter returns, whose body is not statically known: passing `this` to it is refused
(*… passes 'this' as an argument to the function value that the property 'show' returns, whose body is not
known here*), and an own property's getter is checked like any own member (returning a lambda that captures
`this` is refused). The rule over-approximates on purpose: a callee that only **stores** the
lambda it is given (an event subscription, `bus.subscribe(() => this.refresh())`) is refused too, because the
lambda then lives in an object the constructor could call into next (`bus.fire()`), and proving it does not
would need whole-program aliasing. Subscribe after construction instead. A class nothing can derive from is
not checked at all — it may call its own `override` or an inherited open method and pass `this` anywhere:
`this` is exactly that class. Call it after construction, or make it non-open.

**Abstract members** (P40 review r5): an `abstract class` may declare `abstract fn` signatures (no body); it
is never constructed, and a concrete subclass must override every abstract method it inherits. Each target
declares real abstract members — C#, TS and PHP `abstract`, Python `@abc.abstractmethod` on an `abc.ABC`
class. `abstract` on anything but a method, an abstract method with a body or in a non-abstract class, and
constructing an abstract class are refused. A **static** member is never `open`, `override` or `abstract`
(statics are not dispatched virtually; C# CS0112).

**Base-member access through `super`** (P42 D11). Inside an instance member of a class that extends a base,
`super.m(…)` calls the base's body of `m`, `super.p` reads a base computed property, and `super.p = v` runs its
setter. The base's body runs, never an override: the dispatch is static. The member is looked up from the
base up the chain, so it may be declared two levels up.

```pg
open class Entity {
  var stored: i32 = 0
  open fn describe(): string => "entity"
  open var flags: i32 {
    get => this.stored
    set(v) { this.stored = v }
  }
}
class Line : Entity {
  override fn describe(): string => "line/" + super.describe()
  override var flags: i32 {
    get => super.flags | 4
    set(v) { super.flags = v & 255 }
  }
}
```

| | C# | TS | Python | PHP |
|---|---|---|---|---|
| `super.m(a)` | `base.m(a)` | `super.m(a)` | `super(C, self).m(a)` | `parent::m($a)` |
| `super.p` | `base.p` | `super.p` | `super(C, self).p` | `parent::p()` |
| `super.p = v` | `base.p = v` | `super.p = v` | `super(C, C).p.fset(self, v)` | refused (no property setters) |

`C` is the class whose body holds the `super`. Python always spells the two-argument form, because the
zero-argument `super()` raises `RuntimeError` inside a lambda. A compound write (`super.p += 1`) is native on
C#; the other targets expand it into a base read and a base write. `super` works inside a lambda in the
member, and in a 3-level chain.

Refused, each with a diagnostic naming the member:
- a bare `super` value (`let s = super`);
- `super` in a static member, in an operator (C# operators are static), or in a class with no base;
- `super?.m()` (`super` is never null);
- a member found nowhere in the base chain, one declared by an `extern class`, and a static or operator member;
- a stored field (`super.x`): an inherited field reads through `this`, and TS `super.x` would read `undefined`;
- a `private` base member (C# CS0122, TS2341);
- an `abstract` member, which has no body to run (C# CS0205);
- calling a property, reading a method, writing a property with no setter, and `super.p ??= v`.

`super(…)` as the first statement of a constructor is still the base-constructor call (§4.2). A `super`
access counts as a use of the object under construction, like `this`: before every field is assigned it is
refused, and the base body it reaches is checked by the construction rule above.

An **interface body holds bodiless, non-static method signatures only** — no fields, properties,
initializers, operators, or default method bodies (express field-like needs as a getter method). The
checker **enforces conformance**: a class or record declaring `: I` must implement every method `I` (and
its base interfaces) declares, with matching signatures — generic interfaces substitute their type args
(`record Version : Comparable<Version>` must implement `compareTo(Version): i32`); a function-typed (or
tuple-typed) parameter or result matches structurally (P40 review r7: `go(f: () => string)` never matched) —
and a value of a class type converts to an interface type only when the class declares it implements it
(nominal, not structural). Per-target lowering: C#/TS/PHP `interface` + implements clause (also for an
interface imported from another module — P40 review r7: TS/PHP emitted `extends`); Python emits
`class I(abc.ABC)` with `@abc.abstractmethod` stubs (nominal ABC, not a structural `Protocol`).

Generic bounds use `<T: Bound>`, multiple via `<T: A & B>` (C# `where`; TS intersection /
structural). One built-in bound is **`INumber`** — a core marker constraint (like .NET's
`System.Numerics.INumber<T>`) satisfied by the numeric scalars (`i8`..`u64`, `i53`, `f32`, `f64`; not `i128`, §3); `std.math`'s
`min`/`max`/`abs`/`sign`/`clamp`/`round` use it, and a non-numeric type argument is rejected at Polyglot compile time. A
function over a `T: INumber` may call them on its own `T`, on every target (#125). The bound is compile-time-only — erased
from the emitted C#/TS.
Bounds are enforced on **generic types as well as functions** — on every spelled type
(`let b: NumBox<string>` is refused for `class NumBox<T: INumber>`), on explicit construction type
arguments, and on inferred ones (`NumBox("x")`). An interface/class bound needs that type or a subtype
(nominal, by name); a type parameter forwarded from an enclosing generic is not judged against a nominal bound.

**Reference type parameters** (P43 D9, #93). A type parameter is a *reference type parameter* when every
argument it can take is a reference type: a bound is a record, a class (abstract or not) or a union, or its
bound list carries the **`class` marker** — `T: class`, `T: class & IEntry` (`class` is one of the
`&`-joined items, in any position). Its `T?` is then a **native nullable**, not an `Option<T>`: C# `where T :
Named` / `where T : class, IEntry` make `T?` a nullable reference, TS writes `T | null`, Python and PHP hold
`None`/`null`. So `fn get(name: string): T? => this.byName.get(name)` inside `class Registry<T: Named>` returns
the `Map` binding's null as is, and `Registry<Layer>.get` is a `Layer?`. A parameter typed `T?` binds `T` to the
argument's non-null form (`orElse(maybeLayer, layer)` infers `T = Layer`). Every other type parameter
(unbounded, or bounded only by interfaces — C# lets a struct implement an interface, and `(T)null` is then
CS0037) keeps the `Option<T>` form. The rules: a value type (a numeric scalar, `bool`, `char`, an enum, a
tuple) cannot instantiate a `class`-marked `T`, nor can a forwarded type parameter that is not itself a
reference type parameter (C# CS0452); a **nullable** argument is refused for any reference type parameter
(`Registry<Layer?>` would make `T?` both "absent" and "a stored null"); and `class` beside a class/record/union
bound is refused as redundant (C# CS0450), as is `class` with `INumber` or `IMapKey`. The marker is spelled by
the manifest's `generics.classMarker` (C# `class`, first among the constraints) and erased elsewhere.

**A bounded type parameter offers its bounds' members** (P43 D10, #94). Inside the generic body a value `x: T`
reads the fields and computed properties, calls the methods and extensions, and indexes with the indexer
(`operator fn get`) of the bound that declares them: `entry.name.toUpper()` with `T: Named` reads `Named.name`, a
`string`, so the `std.strings` binding applies. Its user operators are those of its **class** bound (a class,
record or union — C# resolves a constrained `T`'s operators on its effective base class), and TS calls them on
that class (`Money.plus(a, b)`). The value stays a `T`; only each use's result takes the member's type, so
`a + b` with `T: Money` is a `Money`, and a compound `t += u` into a `T` slot is refused (the `Money` result does
not fit it). The lookup follows C#'s rules: the class bound is searched first and wins over an interface that
declares the same member (`T: Base & IB`); two interface bounds that reach **different** declarations of a member
make its use ambiguous even when the signatures agree (C# CS0121) — one declaration reached through both (`IB :
IA`) is fine. A member, indexer or operator on an unbounded `T`, or one that no bound declares, is an error (it
used to be emitted verbatim). A `T` converts to its bound or anything the bound derives from (`T: Layer` into a
`Named` slot) and to no other concrete type. `&` is commutative: the class bound is moved first in every bound
list (C# wants `where T : Base, IB`), and a type parameter takes at most one class, record or union bound (C#
CS0406).

**Members of a generic type are typed through the receiver** (P40 slice 7): `Cell<string>.first(): V`
is a `string`, `Box<i32>.value` an `i32`, `Box<i32>.set(v: T)` takes an `i32`, and a member inherited
through `class D<U> : B<List<U>>` sees `B`'s parameter as `List<…>`. A construction without type arguments
infers them from the constructor arguments (`Cell(3)` is `Cell<i32>`, and every target spells it). A
user class's `T?` member reads as `Option<i32>` (the representation its body uses, exactly like a generic
function's `T?` result); an **`extern class`**'s `V?` member is a *native* nullable once `V` is concrete
(`int?` on C#), and is refused while `V` is still a type parameter that may be a value type (a binding's
native null has no faithful form there, §3.C) — a reference type parameter (above, P43 D9) reads it as its own
native `V?`.

**The `T?`-representation boundary** (P40). Those are two distinct types with one meaning: `Option<X>` (a
user generic's `T?` at a concrete use site) and the native `X?` (a concrete type's nullable). The checker
converts between them wherever a value crosses from one to the other, and the null is always the `None`:

| Position | `Option<X>` → native `X?` | native `X?` → `Option<X>` |
|---|---|---|
| `let`/`var` with an annotation, assignment (local, field, element), list-literal element, argument (incl. a generic method's or extension's `U?`), return, a lambda's result (expression body or each `return` of a block body, against the function type it meets), field / record init | `match o { Some(v) => v, None => null }` | `match n { null => None, v => Some(v) }` — never `Some(null)` |
| `==` / `!=` against a native operand (`null`, `string?`, `string`) | compares as `X?`: `slot.peek() == null` is an absence test | — |
| `!`, `?? d` | unwraps (`None` throws / takes `d`) | — |
| `if o != null` on an `Option` local | the narrowed read is the unwrapped `X` | — |

A generic function's `T?` parameter given a native `string?` (or a bare `string`) binds `T = string`, not
`string?`, and the argument converts at the call. Refused, with a diagnostic: an `Option<X>` into a
non-nullable `X` slot (it may be absent; unwrap with `??`, `!` or a match), and `Option<X?>` into `X?`
(`Some(null)` and `None` would both become null). Untouched by the boundary: a `match` on the `Option` itself
and `Option` to `Option`. A `null` match pattern is an identity test on every target (PHP `=== null`, Python
`is None`), so a present `0` or `""` is never read as absent.

### 4.5 Enums vs unions

`enum` is **only** for simple named constants. Data-carrying variants are a `union` (ADT):

```pg
enum Direction { North, East, South, West }
enum HttpCode { Ok = 200, NotFound = 404 }   // explicit values allowed

union Shape {
  Circle(radius: f64)
  Rect(width: f64, height: f64)
  Empty                                       // payload-free case
}
```

A payload-free case of a generic union takes its type arguments from the slot it flows into. Without a slot, the arms of a
`match` or an `if` agree on them: `match x { 2 => Some("two"), _ => None }` is an `Option<string>` (#126). Each arm fixes the
arguments it knows, so `if c { Left(1) } else { Right("a") }` knows both.

| | C# | TypeScript |
|---|---|---|
| `enum` | `enum` | `enum` (or const-union; backend choice) |
| `union` | abstract `record` base + sealed case records, matched by switch | tagged union `{ tag: 'Circle', radius: number } \| …` + `switch (x.tag)` |

`match` over a `union` is **exhaustiveness-checked at compile time** (P3) — a missing case is an error, not
a fall-through.

**An arm after a catch-all is an error** (P44, issue #106): once an unguarded `_`, or an untyped binding that is not a
case (`other =>`), has matched every value, a later arm can never run (*this arm can never match: an earlier arm
matches every value*). A guarded catch-all (`_ if big =>`) and a typed binding (`d: Disk =>`, a type test) are not
catch-alls. In statement position a C# `match` is a `switch` statement, whose wildcard arm prints as `default:`
(`case var _ when …:` when guarded).

**Cases bare or qualified (P43 #95, D7).** A case is written bare (`Circle(r)`, `Empty`) or qualified by its union
(`Shape.Circle(r)`, `Shape.Empty`), in expressions and in `match` arms alike; an enum's arm may be qualified too
(`Direction.North =>`). **Importing a union makes its cases visible** (`import { Shape } from "./shapes"` is enough
to build and match `Circle`); a case can also be imported by its own name. A case that two unions this module sees
share (two modules may each declare a `Circle`, §11) is an error where it is written bare, naming the qualified
forms to choose from; the qualified form always works. An arm must name a case of the matched value's own union
(or enum): `Icon.Circle(r)` against a `Shape` is an error, as is a bare `Circle(r)` that is not one of its cases.
An import that names only cases emits no target import line where cases have no binding (TS, Python).

**An enum is `i32` underneath** (P42 D22, C#'s model; every target stores it as a plain integer):

- Values must fit `i32`; a negative value is allowed (`ByLayer = -1`), and an implicit one is the previous + 1.
  Two names may share a value (an alias); a `match` arm for the second name is refused, and an arm for either
  name covers the other.
- `(i32)e` and `(E)n` are casts, also spelled `E(n)` / `(E)(n)`. `(E)n` is **unchecked**: an undeclared value is
  kept and round-trips through `(i32)`. An enum casts only to and from integer types (enum → enum goes through
  an integer: `(B)((i32)a)`). `E.isDefined(n)` tests whether `n` is a declared value.
- `| & ^ ~` combine values of the **same** enum and yield it (a flags enum needs no keyword); `|=`, `&=`, `^=`
  compound. `e.hasFlag(f)` is `(e & f) == f`. Two values of one enum compare with `==`/`!=`/`<`/…; arithmetic
  needs `(i32)` first. Flag combinations are constants, valid as attribute arguments.
- An undeclared value reaching a `match` with no `_` arm throws the std `Error` `non-exhaustive match` on every
  target; a `_` arm on a match that names every case stays legal, for code that guards against unknown values.

```pg
enum Access { None = 0, Read = 1, Write = 2, Exec = 4 }
let rw = Access.Read | Access.Write
let ok = rw.hasFlag(Access.Write)            // true
let raw = (i32)rw                            // 3
let back = (Access)(raw & 0xFF)              // unchecked: any i32 is kept
let known = Access.isDefined(raw)            // false: 3 is a combination, not a declared value
```

Union values compare **structurally** with `==`/`!=`, as C# compares the case records: the same case with equal
payloads, a record payload by its own equality, a nested union recursively, and anything else — a class
instance, a list — by reference (P40 review r5: TS and PHP compare through a prelude helper; TS compared with
`JSON.stringify`, so a class payload compared by content and an `i64` payload threw, and PHP compared the tagged
arrays with `===`, so a record payload compared by identity).

### 4.6 `is` / `as` (P37 B)

Runtime type tests and checked conversions over **class/record hierarchies** (unions/cases stay `match`'s
job — union values are tagged data and cases are not types to narrow to):

```pg
if x is Circle c && c.r > 0 { print(c.r) }   // `is T name` binds a narrowed local — if-conditions only,
                                             // scoped to the guarded branch (and the rest of the `&&` chain)
let ok = x is Circle                         // bare bool form, any expression position
let d = a as Dog                             // checked conversion -> Dog? — null on failure, NEVER throws
print(d?.nick ?? "not a dog")
```

Emission: C# `is`/declaration-pattern + `as`; TS/PHP `instanceof` guards (never a bare TS `as` assertion —
that has no runtime check); Python `isinstance`. The `if`-binding form lowers to a hoisted
`let name = x as T` + `name != null`, so the emitted binding **outlives the branch**; the name is still
scoped to the `if` in Polyglot. The scope legalizer (P43 D4) renames that binding on every target when the block
declares the name again or when it shadows a live binding (which may be read after the `if`), so both are
allowed — as for a `use` variable, emitted as `<decl> = init; try { … } finally { … }` in the enclosing block.
Refused: tests on unions/cases, enums, scalars, extern/std types,
type parameters (generics are emitted generically — no runtime test can exist), generic instantiations
(type args erase on TS/Python), and provably-unrelated types. Interface tests gate per-target
(`interfaces:runtimeIdentity`, §10.1 #38).

### 4.7 Attributes & portable metadata (P37 D — the three-tier taxonomy)

One usage syntax — `[Name(args)]` before a class/record/function/method — two declaration forms, and the
declaration picks the tier:

```pg
// Tier 2 — portable inert metadata: a pure DATA SHAPE (no body, no constructor, const-envelope params).
attribute Range(min: i32, max: i32)

[Range(1, 8)]
class Box {
  [Range(0, 100)]
  var fill: i32
  constructor() { this.fill = 0 }
}

fn main() {
  print(Meta.has<Box, Range>())                 // true      — a bool literal in the output
  print(Meta.get<Box, Range>()?.max ?? -1)      // 8         — `new Range(1, 8)` inlined at the call site
  print(Meta.member<Box, Range>("fill")?.max ?? -1)         // 100
  print(Meta.param<Box, Range>("scale", "k")?.max ?? -1)    // parameter metadata, same discipline
}

// Tier 1 — pass-through: the binding IS the native annotation line, per target, emitted verbatim
// above the declaration for that target's OWN framework; `import` is a verbatim header line.
extern attribute JsonProp(name: string) {
  actual(csharp)     extern("[Newtonsoft.Json.JsonProperty($0)]") import "using Newtonsoft.Json;"
  actual(typescript) extern("@JsonProperty($name)")               import "import { JsonProperty } from 'class-transformer';"
  actual(python)     refuse
}
```

- **Tier 2 is fully inside §9 faithfulness**: every `Meta` query resolves **at transpile time** and lowers
  to inline constants — no metadata file, no table, no reflection, identical on all four targets, and an
  attached-but-unqueried attribute emits **zero** runtime output — "queried" meaning by any root of the build: a
  multi-file build compiles its roots together (P43 D14(c)), and a module two roots share is one file, so it carries
  the records any of them queries. Zero output includes the import: a module that imports such an attribute only to
  attach it emits no import of it (P44, issue #102; it used to import a name its module never exports). No
  capability is involved (the compiler
  both writes and reads the data), so it works on every target unconditionally. Queries are exact-type,
  definition-site lookups yielding a fresh value per evaluation — no inherited-attribute walk. Attribute
  types cannot be constructed directly. `Meta.member<T, A>("m")` on a member that `T` **inherits** (declared by a
  base class) is a compile error naming the declaring class (P42): it used to return `null` silently. Query the
  declaring class, or walk the chain with `Meta.memberGroups`.
- **Tier 1 is outside the faithfulness guarantee** (H2): Polyglot guarantees the spelling + attachment
  land per the binding, never identical cross-target runtime behavior (C#/PHP attributes are inert
  metadata; TS/Python decorators execute at definition time — bind only semantically-passive
  annotations). Attachment points gate per target (`attributes:target.{type,method,function}` — TS has
  no function decorators); a used attribute with **no arm** (or an explicit `refuse` arm) for a
  configured target refuses loudly (D12) — never a silent drop.
- Attachment points: classes/records, methods, fields/properties, and parameters (both tiers), plus free
  functions (Tier 1 only — `Meta` takes a type, so function metadata has no query surface). Tier 1
  points gate per target: TS has no function or parameter decorators; Python has no field or parameter
  annotations. Values: bool/int/float/string literals, enum members, and non-empty arrays of those —
  each spelled from plugin-spec data (`trueLit`/`falseLit`, `enumMemberOp`, `constArrayOpen/Close`).
  Recorded deferrals: enum-case and `return:` targets, `AllowMultiple`, variable argument values.

**Member tables (P42 R3).** `Meta.members<T, A, V>()` is a `List<MetaMember<T, A, V>>`, with one entry per
member declared by `T` itself that carries `A`, in declaration order. It is an exact-type query like the rest of
this section, unlike .NET's `GetProperties()`: for the inherited members use `memberGroups`. Each entry has
`name`, `attr` (the whole `A` value), a `get: (T) => V` and a `set: ((T, V) => unit)?`. `V` is a union the library
declares once:

```pg
attribute Code(n: i32)
union DxfValue { Real(f: f64), Int(n: i32), Obj(o: CadObject?) }

for m in Meta.members<Line, Code, DxfValue>() {
  let v = m.get(line)              // Real(0.25)
  let set = m.set                  // null for a `let` field or a getter-only property
  if set != null { set(line, Real(1.0)) }   // a setter given another case throws an Error naming the member
}
```

`Meta.memberGroups<T, A, V, C>()` is a `List<MetaGroup<T, A, V, C>>` with one group per class level of `T`, root
base first. Every level is listed, including empty ones. Each group holds `typeName`, `classAttr: C?` (the whole
`C` value of that level, or `null`) and the `members` declared at that level. `MetaMember` and `MetaGroup` live
in `std.meta`. A table links it without an import; import it only to spell the type.

Each evaluation builds a new list of constructions and lambdas. A caller that visits many objects, such as a
writer walking every entity, builds the table once in a module-level `let` and reuses it: a getter or setter
reads or writes the object it is handed. The conformance program `meta_members_module_let` pins this on all
four targets.

A setter tests the case through one helper per union case in its module (P44, #103). The helper unwraps the case
or throws, so the setter reads `_pg_o.x = _pg_asReal(_pg_v, "Line.x")`, and a table of many members carries each
case test once, not once per member. Each module that builds a table declares the helpers it uses. They are private
to it and never imported, and the messages are the same as before.

Each member is matched to one case of `V`, by these rules:
- A case whose payload type equals the member's type wins.
- Otherwise the member takes the single case whose payload is a class or interface the member's type extends.
  The setter downcasts with a checked `as`, and a wrong subtype throws.
- An enum member takes the `i32` case, unchecked: an undeclared value round-trips.
- Nullability must match exactly. Scalars and generic types match exactly only.
- A member that fits no case, or fits several, is an error naming the member and the cases.
- `T` must be a concrete, non-generic class or record. `A` and `C` must be `attribute`s. `V` must be a non-generic
  union whose cases each carry exactly one value.
- A static, private or method member that carries `A` is refused, and so is a generic base under
  `memberGroups`.
- A settable interface-typed member that fits by subtype needs `interfaces:runtimeIdentity`, so TS refuses it.
  A read-only one needs no test and is accepted.

The table is built at transpile time, as an ordinary list literal of constructions and lambdas. There is no
reflection, and the result depends only on `T`'s declarations.

---

## 5. Statements & control flow

```pg
if x > 0 { … } else if x < 0 { … } else { … }
let m = if a > b { a } else { b }          // `if` is also an expression

while running { … }
do { … } while again

for i in 0..n { … }        // 0..n  exclusive ; 0..=n inclusive
for item in items { … }    // any Iterable<T> (§7)

return value
break ; continue
```

Loops iterate **either a range or an `Iterable<T>`** — one form, `for x in seq`. Ranges (`a..b`, `a..=b`)
are recognized by the backends and emitted as C-style `for` loops where the bound is a plain integer range
(readable output), or as iterator loops otherwise. `if`/`match` are expressions, so they can produce values.

**What `for` iterates (P44, issue #107).** Exactly what every target iterates natively, and nothing else: a range, a
`List<T>`, an array `T[]`, an `Iterable<T>` (a `yield` function, §7), and an extern class with an indexer (`operator
fn get`; std's `Bytes`), whose binding promises that its native type iterates its elements. Anything else is an
error, `'<T>' is not iterable`, with a hint where a portable path exists:
- a type with a zero-argument method returning a `List` is iterated through that snapshot: `s.toList()` for `Set`
  and `Queue`, `m.keys()`/`m.values()` for `Map` (§4);
- a `string` is indexed: `for i in 0..s.len()` with `s.charAt(i)` or `s.codePointAt(i)`, which count UTF-16 units on
  every target (§8). A native string loop does not: C# iterates UTF-16 units, TS and Python code points, PHP nothing;
- a scalar, a union, a plain class (also one with a user `operator fn get`) has no `for` form.

**Ranges (P40 A2).**
- **Precedence is Rust's:** `..`/`..=` is the *loosest* binary form and does not chain, so `0..n - 1`,
  `-2..2`, `i + 1..n`, `0..=n * 2` and `0..a ?? 5` all mean what they read as (`a..b..c` is an error).
- **A range is only valid as a `for` iterable** — `let r = 0..5`, `(0..n) - 1` or a range argument is an
  error (*a range ('a..b') is only valid as a for-loop iterable*).
- **Bounds must be integers** (`range bounds must be integers (got f64)`). The two bound types widen to one
  (the narrower bound is widened, as for a binary operator), which is the loop variable's type:
  `for i in 0..n64` gives an `i64` `i`. A pair neither side of which widens (`i64` with `u64`) is an error.
- **Bounds are evaluated once**, start then end, before the first iteration — as in Rust, Kotlin, Swift and
  Python. A body that changes what the end expression would read (`n += 1`, `xs.add(…)`) does not change
  the trip count. Output stays readable: an end that cannot change (a literal, a module value, an immutable
  local or parameter) is re-read in the condition (`i < n`); any other end is hoisted into a temporary
  next to the loop variable (C# `for (int i = 0, __end0 = xs.Count; i < __end0; i++)`, TS `let`, PHP comma
  init; Python's `range()` already evaluates once).
- **An inclusive range may end at its type's maximum** (P40 review B6): `for i in 2147483646..=2147483647`
  runs twice on every target, never wrapping into an endless loop. Where the end is not a literal provably
  below the maximum, C# drives the loop with a wider counter (`for (long i__it = …; i__it <= n; i__it++) {
  var i = (int)i__it; … }`; `Int128`/`UInt128` for 64-bit loop types) and PHP stops a 64-bit counter once
  it overflows (`\is_int($i) && $i <= $n`); TS, Python and other PHP widths cannot overflow there.

**Reachability, returns and definite assignment (P40 review A9/B11).** One flow pass applies the C#/Java
reachability rules: `return`/`throw`/`break`/`continue` never complete; an `if` completes when either branch
does (an `if` without `else` always may); `while true` completes only through a `break` (any other loop may run
zero times, so it always may); `use` completes when its body does; a `try` completes when its body or any
catch does, and its `finally` does. Three errors follow, each a program the targets would otherwise treat
differently:
- **Unreachable code** — a statement after one that never completes (*unreachable code — … remove it*; C#
  CS0162). A trailing `return` after a `try` whose arms all return is therefore an error, not a tsc courtesy:
  the TS guard chain ends in an unconditional rethrow when no catch completes, so tsc proves the end too.
- **A missing return** — a value-returning function, method, getter or extension whose end is reachable
  (*… can reach the end of its body without returning a value*; C# CS0161, TS TS2366, while Python/PHP would
  silently return `None`/`null`). Iterators (`yield`) are exempt. A block-bodied lambda is held to the same
  rule when the function type it flows into has a concrete non-unit result (*this lambda can reach the end of
  its body without returning a value*; C# CS1643); a lambda whose result type is unknown or unit is not.
- **Definite assignment of class fields** — a field without an initializer must be assigned on **every**
  path through each `init` that completes, and before every early `return` in it (*… is not assigned on every
  path through init* / *`init` … returns before field 'x' is assigned*). Both `if` branches must assign; a
  throwing branch needs nothing; an assignment only inside a loop body is not definite. (C# CS8618 otherwise,
  and the field reads 0 / `undefined` / `AttributeError` / `null` per target.)
- **Writes to immutable members** — a `const` and a `static let` are never assignable (*cannot assign to
  immutable static field 'K.X' (declared with 'static let')*; C# CS0198, a PHP class `const`). A `let` instance
  field is assignable only through `this`, directly in a constructor of the class that declares it — not from
  a method, another receiver, a subclass or a lambda (C# `readonly`, CS0191). Inside a class, a static is
  named by its bare name for a write exactly as for a read: a local of that name first, then the enclosing
  class's static (`Counter = Counter + 1` is `K.Counter = K.Counter + 1`), compound operators included.
  A **record field** is never assignable (*cannot assign to record field 'P.x'*; build a copy with `with`).
- **`this` before `init` completes** (P40 review r3) — until every initializer-less field is assigned, `init`
  may only assign fields: no read of an unassigned field, no method call or computed property on `this`, no
  lambda capturing `this`, no passing `this` (Swift's two-phase rule). An instance field **initializer** may
  not use `this` at all (initializers run before the constructor on C#/TS and inside it on Python/PHP). The
  definite-assignment walk follows control flow exactly: a `while true` left by `break`, a do-while body and a
  `finally` that assigns before an early `return` all count. An inherited field counts as assigned (the base
  constructor already ran).
- **Initialization order** (P40 review r3, r4, r5, r6) — TS, Python and PHP run initializers in declaration
  order (C# alone initializes statics lazily, and reads a default), so an initializer is checked against
  everything it **runs**: its own expression, and transitively every body it reaches — functions and static
  methods it calls, constructors (with the class's instance field initializers and the base constructor),
  instance methods (and every override of them), computed property getters **and setters**, user operators and
  indexers (`a + b`, `a == b`, `-a`, `g[i]`, `g[i] = v`, a compound `a += b` (also on a static field named bare
  inside its class), an explicit conversion), static methods (also called by their bare name inside their class),
  static computed properties, extensions, a function **or lambda passed as an argument** (the callee may call it
  at once), a lambda it invokes in place, a lambda **called through a local or a module value** bound to it —
  including a lambda a function **returned** (`let f = adder(); f(1)`, `let add = adder()`, P40 review r7) — and
  the static initializers of every class it uses (defining a class runs them).
  - A **module value** may not reach a module value declared **at or after it in the same file** (*the
    initializer of 'a' calls 'seed', which reads 'b', declared later*; *… runs a lambda passed as an argument,
    which reads 'b', declared later*). A value whose initializer reaches **itself** is a cycle (*… uses 'K',
    which reads 'v' — 'v' reads itself during its own initialization*). It **may** reach a class declared after
    it: the emission order defines every class a value reaches — with its bases and the classes its own statics
    reach — before the value (P40 review r5: `let shop = Shop()` whose constructor builds a later `Item`).
  - An **enum, record, union or interface** is never an order problem, wherever it is declared (P40 review r6):
    the emission order places every declared type that is not a class ahead of all classes and values. Only
    classes are interleaved with values.
  - A **static** initializer may not read a static or module value declared at or after it, nor use (construct,
    read or call a static of) a class declared later, nor a class whose base is declared later. Code **outside**
    its class may not use the class while its statics run (*the initializer of 'Config.users' calls 'join',
    which reads 'Config' while class 'Config' is still being defined*): TS binds the class name only after the
    class is defined. A `static fn` of the same class may (it sees the class's own binding), and so may a lambda
    written inside the class.
  - Exempt: a lambda that is only **stored** (in a field, a collection, a module value that is never called)
    runs later, as do calls inside it; a function only stored as a value (also the lambda a function returns,
    while it is only stored). A call through a local follows every lambda bound or assigned to it (and every
    lambda the call that produced it returns); a call through a module value follows the lambda it is initialized with (a
    `var` module value re-assigned inside a function is followed only into that initializer); a lambda that
    reaches a callee through a field or a collection is not followed (it is stored, not run, where the
    initializer hands it over).
  The targets that run a module top to bottom emit it in that dependency order: enums, interfaces (base
  first), unions, records, functions, extensions, then classes and module values in source order, a class
  moving earlier only for a value that reaches it or to follow a base declared after it (a module value can
  read an earlier one from a static initializer: `let SCALE = 2.0` then `static let FACTOR = SCALE * 3.0`).
- **Member hiding** — redeclaring an inherited instance member without `override` is refused (C# would hide it
  non-virtually, TS/Python/PHP override it); an `open` method takes `override`, anything else is renamed.
  Statics take part (P40 review r4): a static named like an inherited instance member, or the reverse, is a PHP
  fatal, and a static over an inherited static is C# CS0108 (an error under warnings-as-errors) and TS4114 —
  all refused; rename it.
- **Default parameter values** are constants: a literal (optionally negated), `null`, an enum case, or a float
  constant expression over `+ - * /`, which is folded to one literal (`dt: f64 = 1.0 / 60.0`). The fold follows
  the expression's types, as the same expression evaluates at run time: an integer-only part is `i32`
  arithmetic (`1 / 2 + 0.5` is `0.5`), widened where it meets a float; an `i32` overflow or an integer division
  by zero is not folded (and so refused). A negative zero keeps its sign, and an expression whose float literals
  are all `f32` folds in single precision to an `f32` literal (`0.1f + 0.2f` → `0.3f`). A default that is not a
  finite number (`-1e400`, an overflowing product, an `f32` product beyond single precision such as `3.0e38f * 10.0f`)
  is refused — no target can spell it as a constant. A call or
  any other expression is refused — C# and PHP accept only constants there, and Python evaluates a default once.
- **Integer literals take their context's type** (P43 D1) — an unsuffixed integer literal (optionally negated) takes
  the integer type of the slot it flows into when its value fits (`let x: i16 = 5`, `fn f(): u8 => 255`, `h ?? 0`
  on an `i64?` is the i64 `0`), and is an `i32` where nothing types it. The context also includes the other arms
  of an `if`/`match`, the left side of a native `??` (the fallback converts to its type, so `small ?? big` with a
  wider `big` needs a cast) and the sibling elements of a list literal: in `if c { 256 } else { color }` with an
  `i16` color the `256` is an `i16`. Numeric arms of different widths widen losslessly to one type (`i16` with
  `i32` is `i32`, `i32` with `u32` is `i64`); two with no lossless common type (`i64` with `u64`) are an error. A
  slot the value flows into still converts each arm on its own. A suffixed literal (`5i32`) keeps its type.
- **Integer literal range** — a literal outside the range of the integer slot it flows into (nullable or not), or
  of `i32` when it initializes an un-annotated local, is refused (`let v: i32 = 2147483648` — C# typed it
  `uint`). Suffix it (`2147483648i64`). The i64 minimum `-9223372036854775808` is a valid i64 literal on every
  target (PHP spells it `PHP_INT_MIN`).
- **Warnings-as-errors shapes** — a constant `if`/`while` condition (`if true`, `while 1 == 1`, and any condition
  built only from literals, operators and casts that C# folds: `if 1 + 1 == 3`, `if "a" == "a"`; `while true`
  itself is the infinite loop), a self-assignment `x = x`, `== null` on a non-nullable number, bool, char or
  enum value, and a local set to a constant (a literal, an operator or cast over literals, an enum member) and
  never read are refused (C# CS0162 / CS1717 / CS0472 / CS0219). CS0219 fires only when **every** assignment is
  a constant, so a local later assigned a non-constant (`var _last = 0; _last = compute()`) is accepted, read or
  not (P40 review r5). Prefix a deliberately unused local with `_`: such a `let _x = <constant>` that is never
  read has no effect and is not emitted (one later assigned only constants is refused — C# reports it whatever
  its name). An all-lowercase type name (`class point`) compiles under warnings-as-errors: the C# file disables
  CS8981 when one is declared.
- **Function values and operators** — any callee expression may be called (`adder(1)(4)`, `fs[0](4)`, an
  immediately-invoked lambda with typed parameters and an expression body), and so may a function-typed field
  (`h.f(4)`, `(h.f)(4)`, `K.g(4)`). A top-level function is a value of its function type (`apply(five)`; PHP
  passes the first-class callable `five(...)`) when it is a single, non-generic user function without default
  parameters — an overloaded, **generic** or **defaulted** (any parameter with a default) or std function is
  refused as a value (*function 'f' cannot be used as a value: it is generic*): pass a lambda that calls it
  (`(x: i32) => f(x)`). The value names the same target name a call would (its C# link name and PHP unique
  name — P40 review r5). A bare function name as a statement (`five`) is refused: write `five()`. A module
  value of function type is called by name like a local (`let twice = …; twice(4)`). A function
  value has no members and no methods (`g.toString()` is refused). A function value flowing into a function slot
  must have that type, with one relaxation (P40 review r5): **class/interface variance** — a parameter may be a
  SUPERtype of the slot's and the result a SUBtype (`(Animal) => string` where `(Dog) => string` is expected,
  `() => Dog` where `() => Animal` is). C# delegate variance (`Func<in T, out R>`; user classes and interfaces
  are reference types) and TS's function types accept exactly that; Python/PHP are untyped. Scalars (no variance
  for value types), records, nullability and type arguments must match exactly, and a value-returning function
  into `(…) => unit` is refused (C# CS0407): wrap it, `() => five()`. A generic call may not infer a type
  parameter as `unit` from a lambda that returns nothing (`apply<T>(f: () => T)` with `() => print("x")` — C#
  CS0411: there is no `Func<void>`); give the parameter a `(…) => unit` type, or return a value — nor from a
  named function or a `() => unit` local that returns nothing (`apply(hello)`, P40 review r6). `==` and `!=` on
  function values are refused (C# has no equality for a lambda operand — CS0019 — and compares delegates by
  invocation list, TS/Python by identity, PHP closures as objects); the null test `cb != null` stays. A lambda as a
  binary operand is parenthesized on every target (`cb ?? (() => 9)`), and so is a lambda that more of the
  expression follows (Python's `(lambda: 1) if b else None`, a match arm's value — P40 review r6). A lambda flowing into a `(…) => unit` slot must not produce a value (a
  block's `return v`, or an expression body that is not a call); a call body's result is discarded on every
  target, also when the call is a bound property read or lookup (`() => s.len()` — C# `() => { _ = s.Length; }`).
  An expression statement whose value is dropped is spelled the same way. An `operator fn` is reached only
  through its operator, never called by name.
  `??` needs a left operand that can be null (a non-nullable or narrowed one is refused — the fallback is dead
  code, and C#/TS reject it). `>>>` and `>>>=` are refused: shift an unsigned value with `>>`.

**Self-comparison is refused (B11).** Comparing a side-effect-free path with itself — `x == x`, `a >= a`,
`E.A == E.A` — is constant except for NaN (C# CS1718). The NaN test is `Math.isNaN(x)` (std.math, `f64`;
an `f32` widens), on every target.

### 5.1 Exceptions (`try`/`catch`/`when`/`finally`, `throw`)

```pg
class ParseError : Error { constructor(msg: string) { super(msg) } }

fn parseTier(s: string): i32 {
  if s.isEmpty() { throw ParseError("empty tier") }
  return i32.parse(s)           // std string->int parse (static type method, §7) — not a cast
}

try {
  let t = parseTier(input)
} catch (e: ParseError) when (input.length < 3) {
  log("short bad input")
} catch (e: Error) {
  log("other: " + e.message)
} finally {
  cleanup()
}
```

`Error` is the root exception type (→ C# `System.Exception`, TS `Error`). Typed `catch` lowers to C#
typed catch / TS `instanceof` dispatch with rethrow of unmatched types; `when` → C# exception filter / TS
`if`-guard-then-rethrow; `finally` is identical on both. On PHP, `catch (e: Error)` (and an untyped
catch) catches `\Throwable`, so engine errors (`TypeError`, …) are catchable from `.pg` as well (P40 D13).
A catch binding the clause never reads (`catch (e: T)` with `e` unused, or `catch (_: T)`) is dropped from the
output — C# `catch (T)`, Python `except T:` — so no target warns about an unused exception variable.

### 5.2 Deterministic disposal (`use`)

```pg
use file = openFile(path) {
  file.writeLine(data)
}   // file.dispose() runs at block end, even on throw
```

The bound value must be `Disposable` (`interface Disposable { fn dispose(); }`). Lowers to C# `using`
(or `using` declaration) and TS `try { … } finally { file[Symbol.dispose]() }`. Disposal is deterministic
on both — which is exactly why finalizers/GC hooks are refused (§10): `use` is the whole disposal story.

---

## 6. Operators, properties, indexers, extensions

### 6.1 Operator overloading (named methods → symbols)

TypeScript has **no** operator overloading, so a custom `a + b` must lower to a method call there. Polyglot
therefore defines operators as **fixed-named methods**; the C# backend emits real `operator` members,
Python emits the native dunders, and TS emits **static-on-type** methods (`Money.plus(a, b)` — a static
travels with its type and, for `eq`, tolerates a null left operand where an instance call would throw).

| Operator | Method name | | Operator | Method name |
|---|---|---|---|---|
| `+` | `plus` | | `==` | `eq` |
| `-` (binary) | `minus` | | `<` `<=` | `lt` `le` |
| `*` | `times` | | `>` `>=` | `gt` `ge` |
| `/` | `div` | | `-` (unary) | `neg` |
| `%` | `rem` | | `&` `\|` `^` | `band` `bor` `bxor` |
| `<<` `>>` | `shl` `shr` | | `~` (unary) | `bnot` |
| *(hash)* | `hash` — required with `eq` | | | |

Any other `operator fn` name is an error (*'x' is not an operator*).

**A custom `eq` requires an author `hash`** (P40 review A9): `operator fn hash(): i32`, an instance member
hashing exactly the state `eq` compares, so values equal under `eq` hash equally. It becomes C#
`override GetHashCode()` (next to `Equals(T?)`, `operator ==(T?, T?)`), Python `__hash__`, and a `hash()`
method on TS/PHP. No compiler can derive a hash from an arbitrary `eq` body — the generated structural hash
would disagree with it (a C# `HashSet`/`Dictionary`, a Python `set`/`dict` then misbehave) and a constant one
is consistent but degenerate — so a type declaring `eq` without `hash` (or `hash` without `eq`) is refused.

```pg
record Money(cents: i64) {
  operator fn plus(o: Money): Money => Money(this.cents + o.cents)
  operator fn lt(o: Money): bool => this.cents < o.cents
  operator fn explicit(): f64 => (f64)this.cents / 100.0   // explicit conversion: (f64)m
}
// a + b   -> C#: a + b          |  TS: Money.plus(a, b)  |  Python: a + b (__add__)
// a < b   -> C#: a < b          |  TS: Money.lt(a, b)
// (f64)m  -> C#: (double)m      |  TS/Python/PHP: m.toF64()
```

`eq`/`lt` also feed `match` literal/comparison patterns and the generated structural equality.
Comparing against the **`null` literal is always a null test** — it never routes to a user `eq`.
**Explicit conversions** are declared `operator fn explicit(): T` (the return type IS the conversion
target; no parameters); C# emits a native `explicit operator`, method-form targets generate `to<T>()`
and rewrite the cast site. **Implicit** user conversions are refused (invisible call-site injection).
`string`/`bool` conversion targets are refused (toString/truthiness semantics differ per target).
**Compound assignment** on a user type lowers to `target = <op>(target, value)`; through a user indexer
it becomes the get+set pair; the receiver must be a simple name/`this` (hoist a computed receiver to a
local — single evaluation by construction).
On a **built-in** slot (a local, field, static or element of a scalar or `string` type), `t op= v` means
exactly `t = t op v` — the same §3.C wrap, integer division/modulo truncation and concatenation as the
binary operator — with `t`'s receiver and indices evaluated **once**, and `v` converts into `t`'s type as
in a plain assignment. A target whose native compound already means that (the plugin trait
`nativeCompoundAssign`; C#) keeps it; elsewhere the compound expands, an impure receiver/index goes to a
temp first, and the output folds back to `op=` only where the binary op needs no wrap or helper.

**Operands are evaluated left to right** on every target — a binary operator's left operand (and a compound's
target) is read before its right operand runs, as C#, JS and Python do. PHP reads a *variable* operand only
when the operator executes (`$n + bump()` saw `bump()`'s write to `$n`; so did `$n += bump()` and a native
`$this->total += $this->next()`). A target declaring the plugin datum `operandSnapshot` (PHP) snapshots such
a variable into a temp when the right operand may have side effects (`($__c3 = $n) + bump()`) and keeps an
impure compound expanded (P40 review r4).

Operator support is **graded per target** via keyed capabilities
`operatorOverloading:{arithmetic,comparison,eq,indexers,conversion}`: PHP supports `:eq` (`->eq(...)`)
and `:indexers` (`->get`/`->set`) while refusing the rest; C#/TS/Python support all grades.

### 6.2 Properties and indexers

```pg
class Circle {
  var radius: f64
  let area: f64 => 3.141592653589793 * this.radius * this.radius   // read-only computed
  var diameter: f64 {
    get => this.radius * 2.0
    set(v) { this.radius = v / 2.0 }
  }
}

class Grid<T> {
  operator fn get(x: i32, y: i32): T { … }
  operator fn set(x: i32, y: i32, value: T) { … }
}
// grid[x, y]  and  grid[x, y] = v
```

Properties → C# properties / TS `get`/`set` accessors. Indexers → C# `this[…]` / TS `.get(…)`/`.set(…)`
method calls (TS index signatures can't take multiple keys, so the call form is used uniformly). The value
parameter of an indexer `set` (or a property setter) may be named `value`, as above: on C# it is then the
accessor's own implicit `value` (P40 review r7 — it was re-declared, CS0136).

An `extern class` may declare `operator fn get`/`set` too (P42 slice 1; `std.binary`'s `Bytes` does). Then `b[i]`,
`b[i] = v` and a compound `b[i] += v` use the class's **bound** templates (the plugin's `Bytes.get`/`Bytes.set`), so each
target spells the subscript natively: `b[i]` on a C# `byte[]`, a bounds-checked `b[i]` read on a TS `Uint8Array`. An
unbound extern subscript never falls back to the user-class `.get()`/`.set()` call form: on TS that reached
`Uint8Array.prototype.set`, so `b[0] = 2` did nothing.

Only a `List`, an array, an `Iterable`, or a type that declares (or inherits) an `operator fn get` can be subscripted. `m[k]`
on any other type is an error, a `Map` included: call its `get` and `set` methods (P42). A method that happens
to be named `get` is not an indexer.

A computed property may be **static** (`static let level: i32 => Cfg.base * 2`, P40 review r6): C# and TS emit
a static property / static getter; Python and PHP emit a static method that every read calls (`Cfg.level()` /
`Cfg::level()`). A static property **setter** is native on C#/TS and refused on Python (capability
`propertySetters:static` — a class-level assignment would bypass any descriptor) and on PHP (no setters).

An instance computed property may be **`open`**, and a subclass may **`override`** it (P42 slice 5), so an
override can extend the base's accessors through `super.p` (§4.4). The override keeps the base property's
exact type (C# CS1715) and declares the same accessors: a setter only when the base has one (C# CS0546), and
always when the base has one. A getter-only override would hide the inherited setter on TS and Python, so it is
refused, and the message shows the forwarding setter `set(v) { super.p = v }`. An override of a non-`open`
property, or of a stored field, is refused. C# emits `virtual` / `override` on the property; TS marks both
accessors `override`; Python and PHP override by name.

### 6.3 Extension functions

```pg
extension fn string.shout(): string => this.toUpper() + "!"
extension fn List<T>.second(): T? => if this.count >= 2 { this[1] } else { null }
// "hi".shout()  ->  C#: static extension call  |  TS: shout("hi")
```

An extension may declare trailing **default parameters** (`extension fn string.indexOf(needle: string,
from: i32 = 0)`); a call may omit them, and the default is **filled in at the call** on every target —
for a bound (`actual … extern`) extension that is the only way its template's `$1` gets a value. Because the
default is evaluated in the caller's scope, it must be a literal (optionally negated) or `null`. The same
holds for a member of an `extern class`.

An extension is imported by its name like a function (`import { shout } from "./text"`). Where an extension is a
free function in the module scope (TS, Python, PHP), one whose name is also another extension's (`i32.twice` and
`string.twice`) or a top-level function's, value's or type's (`let twice = 7`) is emitted under
`<name>$<Receiver>` (`twice$i32`; `twice__i32` on Python and PHP) — both would otherwise be one declaration
(P40 review r6). C# keeps the extension method's own name; a lone extension keeps its plain name everywhere. A
named import of such a name from another module (`import { twice } from "./m"`) brings in **every** declaration
of it — the plain one and each renamed extension (P40 review r7).

**Specialization** (P42 slice 6). An extension may name a receiver with concrete type arguments beside the generic
one:

```pg
extension fn List<T>.describe(): string => "generic of ${this.count}"
extension fn List<i32>.describe(): string => "i32s"
let a: List<i32> = [1]
let b: List<string> = ["x"]
a.describe()   // "i32s": the specialization for the exact type arguments
b.describe()   // "generic of 1"
```

The extension's key is the receiver's spelling when it has concrete type arguments (`List<i32>`, `i32[]`), and
the type's name when it is generic (`List`, `Array`). A call tries the spelling of its receiver's type first,
then the name, the way C# overload resolution prefers `this List<int>` over `this List<T>`. Inside a generic body
the receiver is `List<T>`, so the call takes the generic extension whatever `T` is at the call site; there is no
runtime dispatch on the element type. Two declarations with one key are a duplicate. On TS, Python and PHP,
where the extensions are free functions, two declarations of one name are emitted apart with the spelling as an
identifier (`describe$List_i32` beside `describe$List`; Python and PHP `describe__List_i32`); C# keeps the plain
name, since its extension methods overload.

**Operators on a type parameter are refused** (P42 slice 6): `a + b`, `a < b`, `a & b` and the other arithmetic,
bitwise and ordering operators on a value of type `T`, bounded or not, unless `T`'s bound declares the operator.
C# has no such operator on a type parameter, and one generic body cannot choose each numeric type's §3.C wrap
on TS, Python and PHP. Write one specialization per type (`List<i32>.sum`, `List<f64>.sum`), or take the
operation as a function argument.

**Known gap: `==` on a type parameter.** It is accepted, but the targets disagree when `T` is a record (TS
compares by reference; the others structurally) and C# rejects `==` on an unconstrained `T` (CS0019). Compare
at a concrete type, or pass the comparison in as a function.

### 6.4 Lambdas & closures

```pg
let double  = x => x * 2              // single untyped parameter: parentheses optional
let add     = (a, b) => a + b         // zero or 2+ params need parens: () => …, (a, b) => …
let typed   = (x: i32) => x + 1       // a type annotation needs parens too
let counter = (n: i32) => { total += n }   // block body; closes over `total`
```

A lambda lowers to a C# lambda (`x => x * 2`) and a TS arrow function (`x => x * 2`) — the arrow
spelling is shared, so this is a pass-through with no per-target rewrite. Captures are by reference on
both targets (PRD §3.A). The **bare single-parameter form is the only place parentheses are optional**;
the canonical formatter prints `x => …` for one untyped parameter and parenthesizes everything else.
Note `=>` is reused for expression-bodied members (§6.1/§6.2) and `match` arms (§4.5) — those are not
lambdas.

**A lambda's body is typed** (P40 review r6). An unannotated parameter takes the type of the function slot the
lambda flows into (`mapS(s => s + "!")` — `s` is a `string`, so the `+` is a concatenation on PHP, and an `i32`
sum wraps on overflow as everywhere else), and a lambda whose parameters are all typed and whose body is an
expression has a function type of its own (`let f = () => "x"` makes `f()` a `string`). The parameter stays
unannotated in the output: each target infers it from the same slot. A local lambda that shadows a top-level
function of the same name is called through its value.

**Loop-variable capture is per-iteration** (issue #46): a closure created inside a `for` loop captures the
loop variable's value *at that iteration*, not a single shared variable. This is the TS `let` / PHP
`use($i)` semantic and matches C#'s own `foreach` (since C# 5); it is the least surprising choice. Targets
whose native `for` differs get a capture shim: C# copies the range binding into a per-iteration local
(`for (var i__it = …) { var i = i__it; … }`), and Python snapshots it as a default argument
(`lambda …, i=i: …`). So `for i in 0..3 { fns.add(() => i) }` yields closures returning 0, 1, 2 on every
target.

**A lambda reads a module value when it runs** (P40 review r5), not when it is created — the exemption §5
grants stored lambdas from the initialization-order rule depends on it. PHP arrow functions capture by value
at creation, so a module value read inside any lambda is emitted as a live global read there
(`$GLOBALS['later']`); the other targets' closures already read the binding.

**Assignment order.** A plain `t = v` names its slot before `v` runs, on every target: `xs[j] = incJ()` writes
`xs` at the old `j`, `d.v = swapD()` the object `d` held before. Python and PHP evaluate the right side first
(manifest `assignmentOrder: "valueFirst"`), so when `v` may have side effects, the target's receiver and indices
that a call could change — a `var` some lambda assigns, a field read, a call — are evaluated into temps ahead
of it there (P40 review r5).

---

## 7. Iterators (`yield`) and sequences

```pg
fn countUp(n: i32): Iterable<i32> {
  var i = 0
  while i < n { yield i; i += 1 }
}
for v in countUp(3) { log(v) }     // 0 1 2
```

A function whose body uses `yield` is an iterator; its return type is `Iterable<T>`. Lowers to C#
`IEnumerable<T>` + `yield return` and TS `function*` + `yield`. `for x in seq` consumes any `Iterable<T>`
(C# `foreach` / TS `for…of`).

### 7.1 `std.sequences` (P42 R6, D13)

`import "std.sequences"` adds eager operations to `List<T>` and `T[]` (not to `Iterable<T>`). They are written
once in `.pg`, not bound to LINQ or `Array.prototype`, so the order and number of lambda calls and every edge
case are the same on all four targets. Every result that is a sequence is a **new** `List`; the receiver is never
changed.

| Operation | Result |
|---|---|
| `map<U>(f: (T) => U)` | `List<U>`, `f` once per element, in order |
| `mapNotNull<U>(f: (T) => U?)` | `List<U>` without the nulls; `items.mapNotNull((x) => x as Line)` tests and casts in one pass |
| `filter(pred)` | `List<T>` of the accepted elements |
| `any(pred)` / `all(pred)` | stop at the first `true` / the first `false` |
| `firstOrNull(pred)` / `lastOrNull(pred)` | `T?`; `lastOrNull` tests from the end and stops at the first match from there |
| `countWhere(pred)` | `i32` (not `count(pred)`: `count` is the property) |
| `fold<A>(initial: A, f: (A, T) => A)` | `A`, left to right |
| `sortWith(cmp: (T, T) => i32)` | a stable top-down merge sort into a new `List`; on a tie the earlier element goes first; the comparer calls are the same on every target, even for an inconsistent comparer |
| `toList()` / `toArray()` | a copy |
| `sum()` | numeric element types only: adds left to right and wraps like the element type's `+` (§3.C), unlike LINQ's checked `Sum`; an `f64` sum is not compensated (unlike Python 3.12's `sum()`). On `i53` and `i128` it is checked like every result of those types: a total outside the range throws instead of wrapping |
| `min()` / `max()` | numeric only; on an empty sequence they throw `Error("min: the sequence is empty")` / `Error("max: the sequence is empty")` |
| `minOrNull()` / `maxOrNull()` | numeric only; `null` on an empty sequence |
| `indexOf(item)` | `i32`, `-1` when absent; the element types of `contains` |
| `indexWhere(pred)` | `i32`, the first accepted index or `-1` |
| `contains(item)` | numeric, `string`, `bool` and `char` element types, whose `==` agrees on every target; for another element type write `xs.any((y) => y == x)` at a concrete type |

On `f32`/`f64`, `min`, `max` and their `OrNull` forms return the **first NaN they meet** (NaN propagates, as JS
`Math.min` does). The numeric operations are specializations (§6.3), one per element type, so calling them on
a `List<T>` inside a generic body is a compile error (no extension applies), not a miscompile. A module that imports
`std.sequences` but calls nothing from it emits nothing on C# and imports nothing on TS, Python and PHP.

### 7.2 `std.money` and exact rounding (P45, issue #74 F1)

`import "std.money"` computes with `i64` minor units (cents). It is written once in `.pg` and never leaves integers, so every
target gives the same result. A result that does not fit an `i64` throws; nothing wraps.

| Function | Result |
|---|---|
| `divRound(a, b, mode)` | `a / b`, rounded once |
| `mulDivRound(a, num, den, mode)` | `a * num / den`, rounded once; the product may need 128 bits |
| `allocate(total, weights)` | shares in proportion to the weights that always sum to `total` (largest remainder; on a tie the lower index) |

`Rounding` is `HalfEven`, `HalfAwayFromZero`, `TowardZero` or `AwayFromZero`. The first two round to nearest and differ on a tie.

**`Fixed(units, scale)`** is an immutable decimal, `units × 10^-scale`: `Fixed(1999, 2)` is 19.99. The scale is chosen at run time,
from 0 to 18; the constructor refuses another one.
- `plus`, `minus`, `compareTo` need equal scales; `rescale(digits, mode)` converts. `times` and `div` take the scale of the result
  and a `Rounding`, and round once. They refuse operands and a result whose scales are more than 18 digits apart.
- `negated()`, `split(weights)` (as `allocate`), `Fixed.parse(text, digits)` (more decimals than `digits` is an error, never a
  rounding) and `toText()` (always `scale` decimals, no exponent, no culture).
- `==` compares units **and** scale: 1.0 and 1.00 differ until one is rescaled. `compareTo` answers for the value.
- The operations are methods, not operators: PHP has no operator overloading for them, and `times` and `div` need a rounding.

`Math.round` of an integer is that integer, exactly, at any size (#125).

`std.math` has two exact helpers next to it: `Math.roundHalfAwayFromZero(x)` for an `f64` (`Math.round` is half-to-even), and
`Math.compareProducts(a, b, c, d)`, the sign of `a * b - c * d` on `i64` values without an overflow.

---

## 8. Strings & characters

Both targets are **UTF-16** — `string` is a sequence of UTF-16 code units on both, so the mapping is near
1:1. `char` is a single UTF-16 code unit (a `number` in TS, `char` in C#). A char literal therefore holds
exactly one character at or below U+FFFF: `'😀'` / `'\u{1F600}'` is an error (*a char is one UTF-16 code
unit — use a string*), as are `''` and `'ab'`. Code points outside the BMP are
surrogate pairs; the std string API exposes code-point iteration for correct handling, and the spec warns
(as C# and JS both do) that indexing yields code *units*, not code points. String interpolation
`"hi ${name}"` lowers to C# `$"hi {name}"` and TS template literals — both first-class on each target.
String `==` is value equality on both targets (C# `string ==`, TS `===`).

**Number text — one rule on every target (P40 A3).** `print`, an interpolation hole and anything else that
turns a number into text follow one rule:
- integers render as **invariant decimal** (`-5`, never a culture's minus sign or digit grouping);
- `f64` renders as **ECMAScript `Number::toString`**: the shortest digits that round-trip, plain notation for
  `1e-7 <= |x| < 1e21` and `e±N` otherwise (`1e+21`, `1e-7`), `-0` as `0`, and `NaN`, `Infinity`,
  `-Infinity`;
- `f32` renders as its **exact value widened to `f64`**, under the `f64` rule: `0.1f` prints
  `0.10000000149011612` everywhere (an `f32` literal denotes the nearest `f32` on every target);
- a `null` reaching a type-parameter hole renders `null`.

So `0.1 + 0.2` prints `0.30000000000000004` and `1e20` prints `100000000000000000000` on C#, TS, Python and
PHP alike, independent of the machine's culture (C# number text goes through a culture-free, file-local
`__PgRt` helper; the generated `Main` no longer pins a culture) and of PHP's `precision` settings. Parsing is
culture-free too (`i32.parse("-5")`, `f64.parse("1e21")`).

**What can be printed.** `print` and an interpolation hole accept exactly the same types: the integer and
float scalars, `bool`, `char`, `string`, and a type parameter. Everything else is a compile error with no
portable text — a record, class, union, list or other collection prints differently on every target. An
**enum** is refused too: C# prints the case name and the other targets its number, so map it to a string
explicitly (a `match` returning the text you want).

**Case mapping.** `toUpperAscii()`/`toLowerAscii()` change only `a`–`z`/`A`–`Z` and keep every other
character — identical on every target. `toUpper()`/`toLower()` are the published **best-effort** tier (§9).

**The string std (`import "std.strings"`, P40 B3).** Every operation is **ordinal** (no culture, no locale:
C# binds the `StringComparison.Ordinal` overloads), every index is a **UTF-16 code unit**, and every argument
out of range throws an `Error` with the same message on every target:

| Function | Result | Throws `Error` when |
|---|---|---|
| `s.len()` | the length in UTF-16 code units (`"😀".len()` is 2) | — |
| `s.charAt(i)` | the unit at `i`, as a one-unit string | `i < 0` or `i >= len` |
| `s.codePointAt(i)` | the code point starting at `i`; a lone surrogate yields its unit | `i < 0` or `i >= len` |
| `s.substring(start, end)` | units `[start, end)` (may split a surrogate pair) | `start < 0`, `end > len` or `start > end` |
| `s.indexOf(needle, from = 0)` | the first unit index `>= from`, else `-1`; an empty needle finds `from` | `from < 0` or `from > len` |
| `s.startsWith(p)`, `s.endsWith(p)`, `s.contains(n)` | ordinal tests | — |
| `s.replaceAll(needle, replacement)` | every non-overlapping match replaced literally (`$$`/`$&` mean nothing) | `needle` is empty |
| `s.split(sep)` | a `List<string>`, empty pieces kept (`"a,,b"` → 3) | `sep` is empty |
| `s.trimAscii()` | strips exactly U+0009–U+000D and U+0020 at both ends (not GS, NBSP or U+FEFF) | — |
| `string.fromCodePoint(cp)` | the code point as a string (2 units when astral) | a surrogate, `cp < 0` or `cp > 0x10FFFF` |
| `compareOrdinal(a, b)` | `-1`/`0`/`1` by UTF-16 code unit (never numeric: `"10"` < `"9"`) | — |

The checks are written **once**, in `.pg`, inside `std.strings` itself, over unchecked per-target primitives
— so the four plugins cannot drift. The primitives (`__pg…`) and the emitted guards (`_pg_…`) use prefixes
user code may not declare or reference. `split` returning `List<string>` does not make `List` visible to a
caller that never imported `std.collections` (§11: an import is visible only to the module that writes it).

**Index units on Python and PHP.** C# and TS strings are UTF-16 natively. Python holds code points and PHP
UTF-8 bytes, so their string std counts through helpers instead (capability `utf16Strings:index`,
"emulated"): an ASCII-only string takes a fast path (Python `str.isascii()`, a PHP byte scan); any other is
indexed through a cached UTF-16 view (Python: astral code points expanded to surrogate pairs; PHP: an
**iconv** UTF-16LE copy — **the PHP target requires `ext-iconv`**, and names it in the `Error` it throws
when a non-ASCII string is indexed without it). The searches (`contains`, `startsWith`, `endsWith`,
`replaceAll`, `split`) use the native code-point / byte operation — which gives the UTF-16 answer for any
well-formed operands — and switch to the same UTF-16 view as `indexOf` when an operand holds a lone surrogate
(P40 review B2), so a lone half never matches differently from one search to the next or from C#/TS.
Printing a lone surrogate writes U+FFFD on every target.

**Binary data (`import { Bytes, BinaryReader, BinaryWriter } from "std.binary"`, P42 R1).** `Bytes` is a
fixed-length, zero-filled byte buffer: C# `byte[]`, TS `Uint8Array`, Python `bytearray`, PHP an `\ArrayObject`
of ints. Every operation is checked on every target, and a failure throws an `Error` with the same text
everywhere:

| Operation | Result | Throws `Error` when |
|---|---|---|
| `Bytes(n)`, `b.length` | `n` zero bytes; the length | `n < 0` (`Arithmetic operation resulted in an overflow.`) |
| `b[i]`, `b[i] = v` | the `u8` at `i`; store one | `i < 0` or `i >= length` (`Index was outside the bounds of the array.`) — Python never wraps `b[-1]` |
| `b.fill(v)` | every byte set to `v` | — |
| `b.toList()`, `Bytes.fromList(xs)` | a copy as `List<u8>` / from one | — |
| `b.copyTo(target, targetOffset, sourceOffset, count)` | `count` bytes copied; an overlapping copy within one buffer behaves as `memmove` | any offset or `count` negative, or either range past its buffer's end |
| `b.slice(start, end)` | a **copy** of `[start, end)` (never a view) | `start < 0`, `end > length` or `start > end` |

The index and length texts are .NET's own: C# keeps the native `byte[]`, whose exceptions are the std `Error`,
and the other three targets' checked helpers throw those texts. `copyTo` and `slice` are guarded in
std.binary's `.pg`, so their message names the whole range.

`BinaryReader(data)` reads `u8`/`i8` and, for 16, 32 and 64 bits, `readU16`/`readI16`/… (little-endian) and
`readU16BE`/… (big-endian), `readF32`/`readF64` (+`BE`) and `readBytes(n)` (a copy). It has `length`,
`remaining` and a plain `position` field: setting it is never refused (PHP has no property setters), and the
next read throws `Error("BinaryReader: cannot read 4 byte(s) at position 2 of 3")` when the value does not fit,
leaving `position` unchanged. `remaining` is `length - position`, so it can be negative.

`BinaryWriter(capacity = 256)` writes the same widths and orders plus `writeBytes(b)`, and `toBytes()` returns
a copy of the `length` bytes written. The buffer doubles as it fills (at least 16 bytes), up to 2³⁰ bytes.
Moving `position` back overwrites in place; moving it past the end and writing zero-fills the gap. A capacity
outside `[0, 2³⁰]` or a write at a negative position throws.

The file functions of `std.io` need Node.js 20.16 or later (22.3 in the 22 line) on TS, and throw an `Error` that says so
elsewhere. Their output needs no `@types/node`, so a browser project can import `std.io` for `print` (#123).

`std.io`'s `readBytes(path): Bytes` / `writeBytes(path, data)` move whole files with no text mode. Because they
take `Bytes`, std.io links std.binary, so `Bytes`, `BinaryReader` and `BinaryWriter` share the namespace of every
program that imports std.io (§11). std.binary gets no output file unless something reaches it.

**Text encodings (`import { Encoding } from "std.encoding"`, P42 R2).** An `Encoding` turns `Bytes` into a
`string` and back with **.NET's exact behaviour on every target**. No target's native codec is used: Node's
`TextDecoder`, Python's and PHP's codecs all differ from .NET and from each other, and a browser has no legacy
encoder at all. All four targets run one `.pg` algorithm over tables generated from .NET 10.

| Member | Result |
|---|---|
| `Encoding.utf8()`, `Encoding.utf16le()`, `Encoding.ascii()` | the built-in encodings (`codePage` 65001, 1200, 20127) |
| `e.codePage` | the code page number |
| `e.decode(data)` | the text of all of `data` |
| `e.decodeRange(data, offset, count)` | the text of `count` bytes from `offset`; a negative argument or a range past the end throws `Error("decodeRange: 3 byte(s) from offset 2 is out of range for length 4")` |
| `e.encode(s)` | the bytes of `s` |
| `e.canEncode(codePoint)` | whether the code point has an **exact** encoding; a best-fit substitute does not count |
| `e.skipBom(data)` | the length of a leading byte-order mark this encoding recognizes (3 for UTF-8 `EF BB BF`, 2 for UTF-16LE `FF FE`), else 0 |
| `e.withReplacementFallback()` | a copy whose encoder writes `?` where the original writes a best-fit substitute |

**Code pages.** Each of 42 pages is its own module with one accessor: `import { cp1252 } from
"std.encoding.cp1252"`, then `cp1252()`. They are Windows 874, 932, 936, 949, 950 and 1250–1258; DOS 437, 720,
737, 775, 850, 852, 855, 857, 860, 861, 863, 864, 865, 866 and 869; ISO-8859-1 to -9, -13 and -15 (28591–28599,
28603, 28605); Mac Roman (10000); and Johab (1361). A page module imports `std.encoding` and nothing else.
`import { codePage } from "std.encoding.codepages"` gives `codePage(cp: i32): Encoding?` over the 42 pages. It returns `null` for any other
number, 65001, 1200 and 20127 included (use the factories for those). The dispatcher imports every page, so a
program that wants one page should import that page instead.

**Decoding**:

- **UTF-8** replaces each maximal ill-formed subpart with one U+FFFD.
- **UTF-16LE** replaces a lone surrogate and an odd trailing byte with U+FFFD.
- **ASCII** decodes a byte at or above 0x80 as `?`.
- **A single-byte page** decodes all 256 bytes as .NET does, C1 controls and private-use code points included.
- **A DBCS page** reads a lead byte and the byte after it as one pair, valid or not. An invalid pair yields the
  page's substitute: U+30FB on 932, `?` on the other pages. A lead byte with nothing after it decodes alone, as
  .NET decodes it. "Nothing after it" means the end of the data, or the end of `decodeRange`'s range, so a range
  that splits a pair decodes like a buffer that ends there.
- **`decode` never strips a byte-order mark.** Call `skipBom` and decode from its result.

**Encoding**:

- **A page** encodes **best-fit** by default, as .NET does: `Ā` becomes `A` on 1252, and `¥` becomes `5C` on 932.
- **A character with no mapping at all** becomes `?`.
- **An astral character** becomes `??` (one `?` per UTF-16 unit, which is .NET's output on every page today). A
  lone surrogate becomes `?`.
- **`withReplacementFallback()`** writes `?` where best-fit would substitute. It changes encoding only.
  Decoding stays .NET's default decoder: .NET's replacement-fallback *decoder* differs from it on some cp932
  and cp950 pairs, and that decoder is not reproduced.
- **UTF-8 and UTF-16LE** encode a lone surrogate as U+FFFD.
- **ASCII** writes `?` for every UTF-16 unit at or above 0x80.

**`canEncode`** is false for:

- an astral code point, on every code page;
- a surrogate, on every encoding;
- anything outside 0–0x10FFFF.

It is true for every scalar value on UTF-8 and UTF-16LE, and below 128 on ASCII. A page's tables are unpacked
the first time they are used: the decode table on the first `decode`, and the encode inverse on the first
`encode` or `canEncode`. They are generated by `scripts/gen-encoding-tables.ps1` from .NET 10, and the CI job
`encoding tables (-Verify)` fails on any difference between the committed tables and a fresh dump.

**Loading a page on demand.** On TS, Python and PHP each page module is its own file,
`__polyglot_std_encoding_cp932` (§11). A browser build can therefore keep the CJK tables out of a 1252 drawing:

1. The `.pg` reader takes an `Encoding` parameter and imports no page.
2. The host loads the drawing's page with `import("./__polyglot_std_encoding_cp932")` and passes `cp932()` to it.
3. To get the page files written, the build adds a second root that imports `std.encoding.codepages`.

Each page file is then written once, and it imports the same `__polyglot_std_encoding` file as the reader. Its
`Encoding` is therefore the class the reader sees.

---

## 9. Faithful-by-default & the published relaxation list (PRD §3.C)

These are the points where C# and JS genuinely differ. Default behaviour is the faithful one; each
relaxation is **opt-in and named**, never silent:

| Concern | Default (faithful) | Relaxation (opt-in / documented) |
|---|---|---|
| `i32`/`u32`/sub-32 overflow | masked at op boundaries in TS (`\| 0`, `>>> 0`, `Math.imul`) so JS wraps like .NET; an unsigned bitwise result (`\|`/`&`/`^` on `u32`, `~` on any unsigned width) is masked to its width on TS, Python and PHP, and C# casts a sub-32 `~`/`-` back to its type | intermediate values below 2⁵³ that .NET would wrap are *not* re-masked unless typed `i32` — made explicit, not silent |
| `i64`/`u64` | TS `bigint` (correct, slower) | — (the two-word `Long` once listed here was rejected in P42: every operator would become a call and `Map` keys by identity would break; when the values fit, the checked `i53` is the fast exact type) |
| `i53` | **checked**: every result and every cast into `i53` outside ±(2⁵³−1) throws the same `Error` on every target (§3); exact on PHP too | — |
| `i128` | **checked**: the same rule at ±(2¹²⁷−1) (§3); exact on PHP too | — |
| list and array indexes | **checked**: an index outside `0..count` throws .NET's text on every target (§4.1) | — |
| `f32` vs `f64` | `f32` rides a JS `number` (double); an `f32` literal is the nearest `f32` on every target, and `f32` **text** is faithful (the exact value widened to `f64`, §8) | `f32` **arithmetic** is relaxed: TS, Python and PHP compute it in double precision. An explicit `(f32)` cast around an operation rounds its result on every target (§3); there is no mode that does so for a whole program |
| number text | **faithful**: integers invariant decimal, `f64` as ECMAScript `Number::toString`, culture- and ini-independent (§8) | — |
| `toUpper`/`toLower` | **published best-effort tier:** JS and Python map full Unicode (`ß`→`SS`, final sigma), C# uses the invariant simple mapping, PHP is ASCII-only. ASCII text is identical everywhere | use the faithful `toUpperAscii`/`toLowerAscii` when identical output matters |
| nullability | `null`/`undefined` normalized to one "absent" | — |
| equality / hashing | `record` gets structural `==`/hash; `class` is identity; identity hash via side `WeakMap` in TS | — |
| record fields in `==` | leaves compare strictly per their own `==`: value types and strings by value, `List<T>`/`T[]`/`Map<K, V>`/class fields by REFERENCE (the .NET default field comparer); nested records recurse structurally; a type's own `operator fn eq` wins (P45, issue #120). Two nulls are equal, and a null and a value are not | — |
| `Math.min` / `Math.max` | as .NET on every target: a NaN on either side gives NaN, and −0 is smaller than +0 (P45, issue #111) | — |
| `Math.round` half values | **half-to-even** (banker's — the .NET default) on every target; TS and PHP carry shims (their natives are half-up / half-away) | — |
| shifts | count masked (`& 31` / `& 63`, the .NET rule) and result wrapped to the operand width on every target | — |
| float `%` | C-style `fmod` (result takes the DIVIDEND's sign — the .NET/JS behavior); Python emits `math.fmod`, PHP `fmod()` | — |
| PHP 64-bit wrap | **published caveat:** PHP has no i64/u64 wrap emulation (no GMP dependency) — i64 arithmetic is faithful only while intermediates stay inside ±2⁶³ (beyond it PHP promotes to float, so an overflowing i64 product prints as a float such as `9223372036854776000` where C# prints the wrapped value); u64 values above 2⁶³−1 have no decimal PHP int and are held as their bit pattern (the row below) | a GMP-backed strict mode could be offered later |
| string index units | **faithful**: `len`/`charAt`/`codePointAt`/`substring`/`indexOf` count **UTF-16 code units** on every target — natively on C#/TS, through helpers on Python and PHP (§8; PHP requires `ext-iconv`). `"é".len()` is 1 and `"a😀b".len()` is 4 everywhere; `compareOrdinal` orders by code unit everywhere (an astral character sorts before U+E000–U+FFFF) | — |
| lone surrogates | a `substring`/`charAt` that splits a pair holds the lone half faithfully (its `len`, `codePointAt` and printed U+FFFD agree everywhere), and every std search matches it by UTF-16 code unit on every target: `indexOf`, `contains`, `startsWith`, `endsWith`, `replaceAll` and `split` agree (`"a\u{1F600}".contains(hi)` is true and `split(hi)` gives 2 parts on all four; Python/PHP switch to the UTF-16 view only when an operand holds a lone half) | **published caveat:** on Python and PHP, two lone halves joined by `+` are not re-paired for `==` (`"\u{1F600}".substring(0, 1) + "\u{1F600}".substring(1, 2) == "\u{1F600}"` is true on C#/TS, false on Python/PHP); `print` still shows the paired character |
| float bit casts | `f32/f64.toBits`/`fromBits` are exact for every non-NaN value (±0 and the infinities included), and binary reads/writes of floats go through them | **published caveat:** a NaN's payload is target-defined: JS engines may canonicalize a NaN written through a `DataView`, and C#'s `double.NaN` is a different bit pattern from JS's. A NaN stays a NaN everywhere |
| PHP `u64` at or above 2⁶³ | a `u64` read from bytes, parsed by `parseHex`, written as a literal or produced by a bit cast keeps its **bit pattern** (a negative PHP int), so writing it back, `toHex`, the bitwise operators, `>>` and a cast to a float or an `i128` agree with C# (P45, issue #119) | **published caveat:** its decimal text and ordering comparisons on PHP are those of the negative int (print it through `toHex` or as an `i128`) |
| `codePoints()` | iterates code points on every target | **published caveat:** a lone surrogate is U+FFFD on C# (`EnumerateRunes`) and kept as is on TS/Python; PHP's `preg_split('//u')` fails on the ill-formed string |
| text encodings | **faithful to .NET 10**: `std.encoding` and its code pages are one `.pg` implementation over tables generated from .NET 10 (`scripts/gen-encoding-tables.ps1`), so every target encodes and decodes byte-for-byte as .NET 10 does, best-fit and replacement characters included (§8). No target's native codec is used | — (a later .NET that moves a mapping is a table regeneration, gated by CI's `encoding tables (-Verify)` job) |

**Determinism honesty (PRD §3.D):** only `+ − × ÷ √` are reproducible across .NET and JS (at matched
width). Transcendentals (`sin`/`cos`/`exp`/`pow`), FMA, and reassociation diverge. Code that needs
identical cross-target results must use the std **fixed-point / soft-float** type (a P7 std module), *not*
`f32`/`f64`. The FruitCake sketch uses only `+ − × ÷ √`, so its eventual conformance test gates on
tolerance + behaviour, never bit-equality.

Two integer edges are §3.D territory as well (documented, deliberately unpinned):
- **`INT_MIN / -1`** — .NET throws `OverflowException`; the wrap targets yield `INT_MIN`. Don't rely on it.
- **integer division or remainder by zero** — .NET throws `DivideByZeroException`, Python `ZeroDivisionError`
  and PHP `DivisionByZeroError`; TS yields a wrapped `0` (`i32`), a `RangeError` (`bigint`) or, on `i53`, the
  overflow `Error`. Check the divisor first.
- **out-of-range float→int casts** — trunc-then-wrap on the wrap targets, target-defined on .NET
  (the CLR conversion is unspecified out of range). In-range casts truncate toward zero everywhere
  (pinned by `cast_float_int.pg`).

(Scalar `parse` on out-of-range or garbage input is **not** in this list: one strict grammar, checked in `.pg`,
throws the same `Error` on every target — §3, pinned by `parse_strict.pg`.)

---

## 10. Refused — not in the grammar (PRD §3.B)

These have **no production** in [`grammar.ebnf`](grammar.ebnf). You cannot write them; if you reach for the
underlying platform API anyway, the type/name simply does not resolve, and P6 adds a *targeted* refusal
diagnostic (e.g. naming `Thread` or `decimal`) so the message is "Polyglot refuses X because …", never a
miscompile.

- **Threads / concurrency primitives** — `lock`, `Interlocked`, `Parallel.*`, thread spawning. Single-
  threaded `async`/`await` only (design in PRD §4.7 — a colored function, author writes the unwrapped `T`,
  per-backend wrapper (`Task<T>`/`Promise<T>`/`async def`), capability-gated; **implemented 2026-07-01**).
- **Runtime reflection** — `Activator`, open-world `Type.GetType(string)`, and **native attribute
  introspection at run time** (`GetCustomAttributes`, `ReflectionAttribute::newInstance`,
  reflect-metadata). (Defeats tree-shaking; #1 bloat source.) The three-way attribute split (P37 §D):
  native runtime reflection is refused, forever; **Tier 1** `extern attribute` pass-through is allowed
  (Polyglot emits the native annotation for the target's OWN framework and never reads it back); **Tier 2**
  `attribute` + `Meta` queries are allowed **because nothing resolves at run time** — the lookup happens
  at transpile time and the output carries only constants (§4.7). Runtime-variant `Meta` queries
  (`Meta.of(expr)`, type-parameter type args, computed member names) are refused **permanently** (M6):
  they would require shipping per-type metadata registries plus a uniform runtime type identity that the
  four targets do not share.
- **Behavior-transforming decorators** (Tier 3) — an attribute is never executable code: TS/Python
  decorators RUN at definition time while C#/PHP attributes never run, so a portable behavior-injecting
  attribute cannot exist (P37 §D.1). If a specific transform is ever wanted, it becomes a fixed
  first-party compiler lowering — never a user-programmable macro.
- **Finalizers / GC hooks** — no `~T()`, no `GC.*`. Deterministic disposal is `use` (§5.2) — that's all.
- **`super` as a value, and `super.field`** — a bare `super` and a stored base field read through `super`
  are refused. `super.m()`, `super.p` and `super.p = v` are supported since P42 (§4.4); P40 D6 refused
  them until the IR had a base receiver.
- **`decimal`** — no `decimal` type or literal (a big-decimal std type may be opted in later).
- **`unsafe` / pointers** — no `unsafe`, `*T`, `&`-address-of, `stackalloc`, raw `Span`.
- **`dynamic` / runtime code-gen** — no `dynamic`, `Reflection.Emit`, `Expression.Compile`.
- **LINQ expression trees** — no `Expression<Func<…>>`. A lambda (§6.4) is *always* an executable closure
  (→ C# delegate, TS arrow function), never code-as-inspectable-data: JS has no portable way to recover a
  typed AST from a function at run time, so there is nothing to lower a queryable tree to.
- **Bit-exact cross-target floats** — not promised; see §9 / PRD §3.D.

### 10.1 Issue-sweep (P36) scope decisions

These clarify or bound features surfaced by the wave-2 coverage sweep (issues #38–#57):

- **Typed `match` patterns / type tests** (#38, relaxed by P37 B4) — a typed arm `x: Circle` IS a runtime
  type test on a concrete **class or union** (C# declaration pattern / TS·PHP `instanceof` / Python
  `isinstance`), narrowing the binding. A type test against an **interface** gates per-target
  (`interfaces:runtimeIdentity`): refused iff a configured target lacks runtime interface identity (TS
  erases interfaces); a C#/Python/PHP-only build allows it.
- **Union `==`** (#57) — **structural** (compares tag + payload), like records; documented in §9.
- **A user `operator fn eq`** (#49) overrides the default structural/reference equality on every target;
  it must come with a matching `operator fn hash(): i32` (§6.1, P40 review A9).
- **Per-iteration loop-variable capture** (#46) — see §6.4.
- **Block-bodied `match` arms** are refused (#51) — a match arm must be an expression (Python/PHP lower
  `match` to an expression fold with no statement block). Extract the block into a function.
- **Member method overloading** is refused (#53) — `fn` overloading is **top-level only**; a duplicate
  same-named method is a declaration-site error. Give the overloads distinct names. Across modules
  (P40 review A8), a call only considers the overloads **visible to the calling module** (its own and the
  ones its imports name): another module's never-imported `check(i32)` cannot win `check(5)`. Two modules
  declaring the same signature is a duplicate, and the error names both modules. An argument applies to a
  parameter only when it converts: a union or enum parameter takes only that type, a declared type never takes
  a scalar (P40 review r5 — `kind(5)` had bound `kind(s: Shape)`). C# links every module's functions into one
  class, so two declarations C# would see as one signature — type parameters differing only in name
  (`same<T>(T)` / `same<U>(U)`), reference types differing only in nullability (`describe(string)` /
  `describe(string?)`) — get signature link names (`same__T`, `describe__stringOrNull`) whether or not
  anything calls them; a lone declaration keeps its name. The signature spelling is **structural**, so it is
  injective over C#'s erased signature (P40 review r6): a plain name stays readable (`i32`, `Shape`,
  `stringOrNull`), and compound types are bracketed by `$`-markers no `.pg` name contains — a tuple
  `$tuple$string$and$i32$end`, a function type `$fn$string$to$i32$end`, type arguments `List$of$i32$end` (each
  `$` is `__` on C#, Python and PHP); a name's own `_` is spelled `$u`, and a name that itself ends in `OrNull`
  closes with `$n`. So `pairOf((string, i32))` / `pairOf((string?, i32))` are `pairOf____tuple__string__and__i32__end`
  / `…stringOrNull…` — both had been `pairOf__x` (CS0111, a PHP redeclare). **Nullability takes part in overload
  resolution**: a maybe-null argument (a `T?` value or `null`) cannot bind a parameter of a concrete non-null type
  and matches a nullable parameter of its own type exactly, so `show(m)` with `m: string?` picks `show(string?)`,
  and a non-null argument still prefers `show(string)`.
- **Namespace and renaming imports** are refused (#39e) — `import * as ns` and `{ a as b }`; import members
  by their own name (`import { a, b } from "…"`). Names are module-scoped (§11, P43 D15).
- **An unresolvable member on a concrete/primitive receiver** is refused, not emitted verbatim (#56a) —
  usually a missing `import`.

---

## 11. Module structure & imports

A `.pg` file is one compilation unit. Top-level declarations are module-public (a `private` opt-out marker
is planned, not yet implemented). Imports are **TypeScript-style**: a named group, namespace, or bare form,
with the module given as a **quoted string specifier**:

```pg
import { sqrt, PI } from "std.math"
import { readText, writeText as wt } from "std.io"   // `as` rebinds an imported name
import * as coll from "std.collections"              // namespace import
import "std.io"                                       // bare: link only
```

`from` and `as` are **contextual identifiers**, not reserved words (so they remain usable as ordinary
names). The specifier is a quoted string with three forms (P47 D25):

- `"std.io"`: a module of the standard library.
- `"./physics"`, `"../geo/shapes"`: a file, relative to the importing file, without `.pg`.
- anything else, such as `"circuits/part"` or `"@mintplayer/circuits/part"`: module `part` of the Polyglot library
  `circuits` or `@mintplayer/circuits`. It never means a file of the project itself.

**Libraries (P47, `docs/libraries.md`).** A library's modules are checked together with the project's, and not generated again:
references name the library's own package. Its classes can be extended and its unions matched like the project's own. Two rules
differ from the project's own modules. An error inside a body of a library is not reported, because the project does not generate
that code; signatures are always checked. And a library emits every `attribute` it declares, queried or not, so that a `Meta`
query in another project finds it. The std types that a target emits as its own come from one shared package then (`Option` on C#,
`Set`, `Queue`, `Fixed`, `Rounding`, `Encoding`, the binary reader and writer, and the `Meta` types), and the std functions are
generated in each project that calls them.

An interpolated string (`"…${}…"`) is rejected as a specifier.

**Target names a user name may collide with.** A user identifier that is a target keyword is respelled on that
target (C# `@switch`, Python/PHP `global_`) or, on a target with no escape (TS), refused. The generated code
**qualifies the runtime names it uses** wherever the target allows it, so a user name that merely spells one keeps
its name (P40 review r5): TS throws `globalThis.TypeError`/`globalThis.Error` and reads `process` from `globalThis`;
Python calls every builtin through the `builtins` module (`builtins.len`, `builtins.range`, `builtins.isinstance(x,
builtins.bool)`, `@builtins.property`; `import builtins` is emitted only when used) and imports `abc`/`asyncio` under
compiler names (`_PG_abc`), so a function `max`, a field `id`, a parameter `len` or a local `str` is emitted as
written — only the name `builtins` itself is escaped (`builtins_`), and a user name `Exception` (the spelling of
std's `Error`) is refused; PHP names `\Exception`. Where a name cannot be qualified, the escape applies only to the
binding kind that collides: on PHP a builtin **function** name is suffixed only for a free function (`fn intdiv` →
`intdiv_pg`; a method or field `intdiv` keeps its name), and a builtin **class** name only where a type name is
spelled (`class Directory`/`Generator`/`TypeError` → `Directory_`, also in `new`, `::` and type positions; a field
`directory` or `error` keeps its name). A TS runtime global the output cannot qualify everywhere (`Math`, `Number`,
`String`, `BigInt`, `Array`, `JSON`, `Promise`, `console`, `globalThis`) is refused as a user name — as a name the
output **binds** (a declaration, parameter or local, P43 D5): a field or member `Math` is reached through its
object and never shadows the global, and a union case counts only on a target that binds its name (Python and PHP;
not TS, which constructs cases inline). Each refused case is reported at its own position. On TS a **class
or record** named `Object` is refused too (manifest `identifiers.classNames`): it is TS2725 under `--module
nodenext` (P40 review r6) — an enum, field or local of that name is fine, and `Symbol` is allowed. A unit check
scans every manifest's templates and prelude for unqualified runtime references the lists do not cover — calls,
`new`, member heads, and TS lib types in type positions (`Record<…>`, `Partial<…>`; the union-equality helper
spelled `Record<string, unknown>`, which a user `class Record` shadowed: TS2315) — and for any bare Python builtin,
so this cannot drift. PHP refuses to redeclare **any** builtin function, used or not; the
list covers the ones the output calls and the common names — a user function named like another PHP builtin is
still a PHP fatal (rename it). On C#, a user `_` is respelled `__u` (`identifiers.renames`):
the output writes a dropped value as the discard `_ = …`, which a variable named `_` would capture. A user type
may not reuse a **core type** name (`Error`, `Iterable`, `Array`, `Option`, `INumber`): std code relies on them
(*'Error' redeclares the std core type 'Error'*) — in any module, since every module sees the core types (P43 D16,
R3; before P43 only the entry was checked). A respelled name is part of that target's public surface —
pick another name for an exported API.

**Resolution** (PRD §4.5, PLAN P12): `std.*` resolves from the compiler's embedded registry; other
specifiers resolve through a pluggable module loader. The CLI resolves `./x` and `../x` relative to the importing
file. Before P47 `"a.b.c"` meant `<root>/a/b/c.pg`; that form is refused, with the relative path to write when the
file exists.

**Visibility (P40 D16).** An import makes names visible **only to the module that writes it**: a bare
import (`import "./x"`, `import "std.strings"`) every name of that module, a selective one only the names it
lists. A module's own imports do not leak to the modules importing it — `std.strings` imports
`std.collections` for `split`'s `List<string>`, yet a caller that names `List` imports `std.collections`
itself (using the returned list without naming its type needs no import). The `lib` prelude
(`pgconfig.json` / `--lib`) is visible everywhere, and `std.core` (`Error`, `Option`, `Iterable`, …) always
is. A name used without the import that makes it visible is a compile error naming the import to add.
Several import statements from one module **merge** (P43 D8, #98): `import { a } from "./m"` and `import { b } from
"./m"` see both names, every statement's names are validated, and the output imports the module once.

**Module-scoped names (P43 D15, issue #86).** Types, union cases and module values belong to their module: two
modules may each declare `Shape`, and each module's references mean the declaration that module sees. **A module
may see only one declaration of a name** — its own, an imported one, or a `std.core` / `lib` name every module
sees — so declaring a name the module also imports, importing one name from two modules, or using a name that two
whole-module imports both bring is a compile error, reported at that declaration, import or use (a collision is
an error, never a silent pick). A local still shadows a module value of its name. Functions stay overload sets: a
call considers the overloads its module sees, and two functions of one signature conflict only in a module that
sees both. Extensions likewise: two modules may each declare `i32.twice`, a call binds the one its module sees,
and the two are a duplicate only in a module that sees both. A std module that another std module links is not seen by a user module that does not import it
(`std.io` links `std.binary`), so it does not take its names away from the program. Whether a target can print two
declarations of one name is a target fact (manifest `namespaceGranularity`): every TypeScript and Python file is
its own namespace, so each `Shape` lands in its module's file, and a file that would have to print two of them
under one name (it declares one and imports another) is refused.

**C# and PHP: directory = namespace, file = class (P43 D18, D12).** A module's types go into the namespace of its
source folder: the target-wide root namespace (the `namespace` option) followed by the folders from the **source
root** down, each PascalCased (`shapes/round/disk.pg` → `Root.Shapes.Round`; PHP `Root\Shapes\Round`). The source
root is the pgconfig's directory, or its `"sourceRoot"` folder (config-relative, P44 D6, issue #101) when set; a
module outside it is an error. Std modules take the root namespace whatever the source root is (D12). Its
functions and module values go into a static class per module named after the file, `<Stem>Module`
(`disk.pg` → `DiskModule`; a dotted stem joins its parts, `app.helpers.pg` → `AppHelpersModule`); PHP makes it a
`final class` with static members, and a module value's initializer runs as a statement after the class. A call,
a module-value read or (C#) an extension call into another module names that class, qualified with the namespace
when it differs (`global::Root.Shapes.DiskModule.area(d)`); an extension is still declared with `this`, so host code
writes `d.scale(2)`. A name that starts with a digit gets a leading `_` (`3d` → `_3d`, `03_intro.pg` →
`_03IntroModule`); a non-ASCII name is kept when the target's identifier rule allows it (manifest
`moduleLayout.identifierCharacters`: C#'s Unicode categories, PHP's bytes) and refused otherwise. Two user types of
one name in **one folder**, or a root-folder type named like a std type, are refused, naming both modules (PHP
compares case-folded); in different folders they are distinct. The core and std declarations live in the root
namespace, in the `PolyglotStd` class on C#. A bare import emits
real target imports for every name (TS `import { … }`, Python `from x import *`), so an extension-only module
links. A target's imports are completed from what each file's **lowered** code references, not only from its
source imports (P40 review r6): a record or extension default filled in at a call site in another module names the
default's own types (`P(1)` becomes `P(1, Color.Blue)`), so `Color` — and a type a third module declares — is
imported there too. A name with **no runtime binding** on a target is never imported as a value (P40 review
r7; manifest `typeOnlyImports` / `unboundImports`): TS imports a union or interface with `import type { … }`
and drops a union case's name (cases are constructed inline), Python drops a union's and its cases' names
(tagged dicts) but imports an interface (an ABC); C# and PHP import no names. Importing one used to fail at run
time (Python `ImportError`, Node "does not provide an export named"). On a target whose every file is one namespace
(TS, Python), an imported function or extension name that another binding of the file shares — its own overload, or
the same name from a second module — is imported under an alias in the OUTPUT (`import { twice as twice$m2 }`,
Python `twice__m2`) and the file's calls name the alias (P43 D16, R2: the importer resolves the clash, so the
imported module's text never depends on who imports it). Renaming (`as`) and namespace (`* as ns`) imports in the
SOURCE are refused (PRD §3.B, #39e). `expect`/`actual` (target-gated capabilities) and `extern` (the FFI hatch) are implemented as
of P7.

**Std module files (P42 D21).** On a target where every emitted file carries its own prelude (TypeScript,
Python, PHP; manifest `preludePerFile`), each std module except `std.core` that has emitted declarations is
written once per target per build, as its own file in the target's **shared directory** (P43 D11): `sharedOutput`
in pgconfig.json when set, else the common folder of that target's `include` output templates (each up to its
first placeholder other than `%(TargetLanguage)`), else the folder the outputs fall back to. The C# shared prelude
`__polyglot_prelude.cs` goes there too. Each file is named `__polyglot_std_<module>` with the module's dots turned
into `_` (`std.io` → `__polyglot_std_io.ts`, `std.strings` → `__polyglot_std_strings.py`). Every file that
uses one of its declarations imports it like a user module. A module with only extern bindings (`std.math`) has
no file; `std.collections` has one since P42 slice 6 (its `Set` and `Queue` are `.pg` classes). A module linked
by `--lib` / pgconfig `lib` gets its file even when nothing calls it. `std.core` stays copied into each file, and C# keeps std in the entry or its shared prelude file.
Host code may name these files, so **the basename `__polyglot_std_<module>` is a stable contract**, and so is
each `std.encoding.cpNNN` page module's accessor (`cp932()`): changing either is a breaking change with a
release note. The prefix `__polyglot_std_` is reserved, in any letter case
(a case-insensitive filesystem would merge `__POLYGLOT_STD_io` with `__polyglot_std_io`): a user module whose
file name starts with it is refused, and so is an entry file or an `include` rule output that would take such
a name. Module basenames must also differ in more than letter case (`Util.pg` and `sub/util.pg` cannot share a
closure). Roots that write into one output directory share its std files, so they must agree on the
closure-scoped target options that shape them (the PHP namespace). A disagreement is a build error, not a
silent overwrite.

**Files in other folders (P43 D13).** TypeScript, Python and PHP import across output folders with a relative path
in the target's spelling (manifest `relativeImports`): TS `./x`, `../a/x`; PHP `require_once __DIR__ . '/../a/x.php'`;
Python package-relative, `from .x import f`, `from ..a.x import f`. **Python output is a
package**: the shared directory is the top package, every folder from an output up to it holds an `__init__.py`
(two header lines, nothing else; one the user wrote is left alone), and an entry runs as a module from the folder
above it — `python -m gen.main`, not `python gen/main.py`. Every output must lie at or below the shared directory (a
relative import cannot climb above the top package), no source file may be named `__init__`, and each folder and
file name inside an import must be a Python identifier and no keyword (`from .my-dir.x import f` would not parse).
A build that breaks one of these rules is refused, naming the file or folder.

Platform/SDK/environment APIs (`window`, `System.Windows.Forms`, …) are **not** in the core language at
all: the core is a pure translator + a declarative emit engine, and all such APIs — plus the **target
backends themselves** — arrive via **declarative plugins** named in a workspace config (`pgconfig.json`) that
also declares the target *environments* (desktop/web/mobile/…). Downloaded plugins are declarative data
(safe, versioned); local plugins may be full-power. A `.pg` module that imports a plugin's public API is
constrained to that plugin's targets/environments (off-target use is a compile error). See the design note
**[`../design/plugins-and-targets.md`](../design/plugins-and-targets.md)**.

---

## 12. Worked mapping example (end-to-end intent)

```pg
union Shape { Circle(r: f64), Rect(w: f64, h: f64) }

fn area(s: Shape): f64 => match s {
  Circle(r)  => 3.141592653589793 * r * r,
  Rect(w, h) => w * h,
}
```

**Intended C#:**
```csharp
abstract record Shape;
sealed record Circle(double R) : Shape;
sealed record Rect(double W, double H) : Shape;

static double Area(Shape s) => s switch {
    Circle c   => 3.141592653589793 * c.R * c.R,
    Rect r     => r.W * r.H,
};
```

**Intended TypeScript:**
```ts
type Shape = { tag: "Circle"; r: number } | { tag: "Rect"; w: number; h: number };

function area(s: Shape): number {
  switch (s.tag) {
    case "Circle": return 3.141592653589793 * s.r * s.r;
    case "Rect":   return s.w * s.h;
  }
}
```

Both are idiomatic and readable in their target — the v0.1 acceptance bar (PRD §2). The full sample set in
[`samples/`](samples/) exercises every §3.A feature this way; [`samples/fruitcake_sketch.pg`](samples/fruitcake_sketch.pg)
pressure-tests the surface against a real program (the MintPlayer.AI FruitCake physics).

---

## 13. Sample index

| File | §3.A features exercised |
|---|---|
| `01_functions.pg` | functions, overloading, default params, recursion, lambdas/closures, expression bodies |
| `02_records_operators.pg` | records, operator overloading, computed properties, structural equality, `with` |
| `03_enums_unions_match.pg` | enums, unions (ADTs), pattern matching + exhaustiveness, guards |
| `04_generics.pg` | generic types & functions, constraints, interfaces, indexers |
| `05_iterators.pg` | `yield` iterators, `for…in`, ranges, lazy sequences |
| `06_exceptions.pg` | custom errors, `throw`, typed `catch`, `when` guard, `finally` |
| `07_using_disposal.pg` | `Disposable`, `use` deterministic disposal |
| `08_extensions.pg` | extension functions on `string` and generic types |
| `09_strings.pg` | interpolation, `char`, UTF-16 / surrogate handling, value equality |
| `fruitcake_sketch.pg` | **north-star surface test:** mutable classes, records, generics, nullability, tuples, `match`, lambdas, ranges, std math — modeled on the real FruitCake solver |
