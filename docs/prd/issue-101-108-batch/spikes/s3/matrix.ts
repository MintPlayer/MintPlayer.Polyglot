// S3 (#104): which spelling keeps tsc's literal narrowing from surviving a call that mutates a field.
// P = plain (0.10.9), L = left (the field read) widened, R = right (the literal) widened.
enum Kind { A = 1, B = 2 }
enum SKind { A = "a", B = "b" }
class Cursor {
  code: number = 0; flag: boolean = false; name: string = ""; kind: Kind = Kind.A; skind: SKind = SKind.A;
  big: bigint = 0n; next: Cursor | null = null;
  static cur: number = 0;
}
declare function advance(c: Cursor): void;
declare function nonNull(c: Cursor | null): Cursor;
const arr: number[] = [0];

// number
export function nP(c: Cursor) { if (c.code === 100) { advance(c); if (c.code === 200) return 1; } return 0; }
export function nL(c: Cursor) { if ((c.code as number) === 100) { advance(c); if ((c.code as number) === 200) return 1; } return 0; }
export function nR(c: Cursor) { if (c.code === (100 as number)) { advance(c); if (c.code === (200 as number)) return 1; } return 0; }
// bool
export function bP(c: Cursor) { if (c.flag === true) { advance(c); if (c.flag === false) return 1; } return 0; }
export function bL(c: Cursor) { if ((c.flag as boolean) === true) { advance(c); if ((c.flag as boolean) === false) return 1; } return 0; }
export function bR(c: Cursor) { if (c.flag === (true as boolean)) { advance(c); if (c.flag === (false as boolean)) return 1; } return 0; }
// bool, plain truthiness (not a compare: is it narrowed?)
export function btP(c: Cursor) { if (c.flag) { advance(c); if (c.flag === false) return 1; } return 0; }
// string
export function sP(c: Cursor) { if (c.name === "a") { advance(c); if (c.name === "b") return 1; } return 0; }
export function sL(c: Cursor) { if ((c.name as string) === "a") { advance(c); if ((c.name as string) === "b") return 1; } return 0; }
export function sR(c: Cursor) { if (c.name === ("a" as string)) { advance(c); if (c.name === ("b" as string)) return 1; } return 0; }
// numeric enum
export function eP(c: Cursor) { if (c.kind === Kind.A) { advance(c); if (c.kind === Kind.B) return 1; } return 0; }
export function eL(c: Cursor) { if ((c.kind as Kind) === Kind.A) { advance(c); if ((c.kind as Kind) === Kind.B) return 1; } return 0; }
export function eR(c: Cursor) { if (c.kind === (Kind.A as Kind)) { advance(c); if (c.kind === (Kind.B as Kind)) return 1; } return 0; }
// string enum
export function seP(c: Cursor) { if (c.skind === SKind.A) { advance(c); if (c.skind === SKind.B) return 1; } return 0; }
export function seL(c: Cursor) { if ((c.skind as SKind) === SKind.A) { advance(c); if ((c.skind as SKind) === SKind.B) return 1; } return 0; }
export function seR(c: Cursor) { if (c.skind === (SKind.A as SKind)) { advance(c); if (c.skind === (SKind.B as SKind)) return 1; } return 0; }
// bigint
export function giP(c: Cursor) { if (c.big === 1n) { advance(c); if (c.big === 2n) return 1; } return 0; }
export function giL(c: Cursor) { if ((c.big as bigint) === 1n) { advance(c); if ((c.big as bigint) === 2n) return 1; } return 0; }
export function giR(c: Cursor) { if (c.big === (1n as bigint)) { advance(c); if (c.big === (2n as bigint)) return 1; } return 0; }
// T | null against null
export function zP(c: Cursor) { if (c.next === null) { advance(c); if (c.next !== null) return 1; } return 0; }
export function zL(c: Cursor) { if ((c.next as Cursor | null) === null) { advance(c); if ((c.next as Cursor | null) !== null) return 1; } return 0; }
export function zR(c: Cursor) { if (c.next === (null as Cursor | null)) { advance(c); if (c.next !== (null as Cursor | null)) return 1; } return 0; }
// switch
export function wP(c: Cursor) { switch (c.code) { case 100: advance(c); if (c.code === 200) return 1; } return 0; }
export function wL(c: Cursor) { switch (c.code as number) { case 100: advance(c); if ((c.code as number) === 200) return 1; } return 0; }
// optional chaining
export function oP(c: Cursor | null) { if (c?.code === 100) { advance(nonNull(c)); if (c?.code === 200) return 1; } return 0; }
export function oL(c: Cursor | null) { if ((c?.code as number | undefined) === 100) { advance(nonNull(c)); if ((c?.code as number | undefined) === 200) return 1; } return 0; }
// early return
export function rP(c: Cursor) { if (c.code !== 100) return 0; advance(c); if (c.code === 200) return 1; return 2; }
export function rL(c: Cursor) { if ((c.code as number) !== 100) return 0; advance(c); if ((c.code as number) === 200) return 1; return 2; }
export function rR(c: Cursor) { if (c.code !== (100 as number)) return 0; advance(c); if (c.code === (200 as number)) return 1; return 2; }
// static
export function stP(c: Cursor) { if (Cursor.cur === 100) { advance(c); if (Cursor.cur === 200) return 1; } return 0; }
export function stL(c: Cursor) { if ((Cursor.cur as number) === 100) { advance(c); if ((Cursor.cur as number) === 200) return 1; } return 0; }
// element
export function elP(c: Cursor) { if (arr[0] === 100) { advance(c); if (arr[0] === 200) return 1; } return 0; }
// maintainer row: a `var` local that a lambda assigns, compared, then the lambda called
export function lamP() { let code = 100; const adv = () => { code = 200; }; if (code === 100) { adv(); if (code === 200) return 1; } return 0; }
export function lamParam(code: number) { const adv = () => { code = 200; }; if (code === 100) { adv(); if (code === 200) return 1; } return 0; }
// null-narrowed field, then a non-null assertion after the call
export function znP(c: Cursor) { if (c.next === null) { advance(c); return c.next!.code; } return 0; }
export function znL(c: Cursor) { if ((c.next as Cursor | null) === null) { advance(c); return c.next!.code; } return 0; }
// truthiness narrows, then a widened compare
export function btL(c: Cursor) { if (c.flag) { advance(c); if ((c.flag as boolean) === false) return 1; } return 0; }
// a field narrowed to a literal, then passed where its declared type is wanted
declare function takesNum(n: number): void;
export function passP(c: Cursor) { if (c.code === 100) { advance(c); takesNum(c.code); } return 0; }
