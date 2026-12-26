/**
 * What certain-edge precision (scip-edges.ts) allows scip-typescript alone: `literalKey`, at the
 * end, and in `adjusted` `local_member`. scip-typescript keeps a member of a type literal (`{ fetch?: F } & X`) a
 * local of its file, so another file reads it as a local of its own that it never defines.
 * That read is the target only when SCIP itself ties the two: the read is a member read on
 * a receiver SCIP declares as `x: T`, T is the declaration the target sits under, and the
 * target is a member of the one literal `type T = {` or `interface T {` opens, read by
 * tokens (comments and strings aside), not of a literal nested in it, after it or beside it
 * (`{ … } & { m`). A shared name alone is no evidence: two type literals may both have a
 * `fetch`. A member this cannot place gets no credit: a missed credit lowers `adjusted`,
 * a wrong one is the bug.
 */
import type { CxxEdge } from './scip-cxx.ts';
import { names, type Occ, type ScipText } from './scip-text.ts';

/** Where `o` starts on its line, as an index into that line. */
const startOf = (scip: ScipText, o: Occ) =>
  (scip.lines(o.path)[o.line] ?? '').length - o.rest.length;

/** The source of one file from where `a` starts to where `b` starts (`a` first). */
function sourceBetween(scip: ScipText, a: Occ, b: Occ): string {
  const lines = scip.lines(a.path);
  if (a.line === b.line) return (lines[a.line] ?? '').slice(startOf(scip, a), startOf(scip, b));
  return [
    (lines[a.line] ?? '').slice(startOf(scip, a)),
    ...lines.slice(a.line + 1, b.line),
    (lines[b.line] ?? '').slice(0, startOf(scip, b)),
  ].join('\n');
}

/**
 * The declaration SCIP makes last before `def` in its file, of anything but a local, a type
 * parameter (`Opts#[T]`) or a parameter (`f().(x)`): the one `def` sits under, if any. A
 * later `const x = { fetch }` is `x`, not the type before it.
 */
function declaredUnder(scip: ScipText, def: Occ): Occ | undefined {
  let last: Occ | undefined;
  for (const o of scip.byPath.get(def.path) ?? []) {
    if (!o.def || o.symbol.startsWith(`${def.path} local `) || /[\])]$/.test(o.symbol)) continue;
    const before = o.line < def.line || (o.line === def.line && o.rest.length > def.rest.length);
    const later =
      !last || o.line > last.line || (o.line === last.line && o.rest.length < last.rest.length);
    if (before && later) last = o;
  }
  return last;
}

/**
 * The tokens of TypeScript source: words, `=>`, and single punctuation characters, with
 * comments and string literals left out. Undefined for a template literal holding `${`,
 * whose nesting this does not follow: no tokens, no credit.
 */
export function tokens(text: string): string[] | undefined {
  const out: string[] = [];
  const lexeme =
    /\s+|\/\/[^\n\r\u2028\u2029]*|\/\*[\s\S]*?\*\/|'(?:\\.|[^'\\\n])*'|"(?:\\.|[^"\\\n])*"|`(?:\\.|[^`\\])*`|[\p{L}\p{N}_$]+|=>|\/\*[\s\S]*|[\s\S]/uy;
  for (let at = 0; at < text.length; ) {
    lexeme.lastIndex = at;
    const [t] = lexeme.exec(text) as RegExpExecArray;
    at += t.length;
    // An unclosed string or comment, or a template that nests code: past here, unknown.
    if (/^['"`]$/.test(t) || (t.startsWith('/*') && !t.endsWith('*/')) || /^`.*\$\{/s.test(t))
      return;
    if (/^\s|^\/[/*]|^['"`]/.test(t)) continue;
    out.push(t);
  }
  return out;
}

/** The index after the `<…>` that opens at `at`, brackets balanced; `at` when none opens. */
function afterAngles(ts: readonly string[], at: number): number | undefined {
  if (ts[at] !== '<') return at;
  for (let depth = 0, i = at; i < ts.length; i++) {
    if (ts[i] === '<') depth++;
    if (ts[i] === '>' && --depth === 0) return i + 1;
  }
  return undefined;
}

/**
 * Whether `text`, from a type's name to its member, is `Name<…> = {` (a `type`) or
 * `Name<…> extends A, B<…> {` (an `interface`) and then the member's place in that one
 * literal: never out of it, inside no literal nested in it. Comments and strings aside.
 * Anything else, `= Other;`, `= { a: 1 } & { m`, `= Wrap<{ m`, gives no credit.
 */
export function directMember(kind: 'type' | 'interface', text: string): boolean {
  const ts = tokens(text);
  if (!ts) return false;
  let at = afterAngles(ts, 1);
  if (at === undefined) return false;
  if (kind === 'type') {
    if (ts[at] !== '=' || ts[at + 1] !== '{') return false;
    at += 2;
  } else {
    if (ts[at] === 'extends') {
      for (at++; at < ts.length && ts[at] !== '{'; ) {
        const next = afterAngles(ts, at);
        if (next === undefined) return false;
        if (next === at && !/^([\p{L}_$][\p{L}\p{N}_$]*|[.,])$/u.test(ts[at] as string))
          return false;
        at = next === at ? at + 1 : next;
      }
    }
    if (ts[at] !== '{') return false;
    at += 1;
  }
  let depth = 1;
  for (const t of ts.slice(at)) {
    if (t === '{') depth++;
    if (t === '}' && --depth === 0) return false;
  }
  return depth === 1;
}

/**
 * `type` or `interface` when `before`, the source up to a type's name, ends in that keyword,
 * read by tokens (comments and strings aside: `"https://x"; type` is a type), so lines and
 * comments between are allowed: `type /* x *\/\n T`. A member named `type` (`a.type`) is
 * not one, and source the tokens cannot read (an unclosed comment) gives no credit.
 */
export function declarationKind(before: string): 'type' | 'interface' | undefined {
  const ts = tokens(before);
  const [kind, prior] = [ts?.at(-1), ts?.at(-2)];
  if ((kind !== 'type' && kind !== 'interface') || prior === '.') return;
  return kind;
}

/** How many lines before its name a declaration's keyword may stand. */
const DECLARATION_LINES = 4;

/** `owner` and its symbol, when `def` is a direct member of the type SCIP declares it under. */
function ownerOf(scip: ScipText, def: Occ): string | undefined {
  const owner = declaredUnder(scip, def);
  if (!owner?.symbol.endsWith('#')) return;
  const lines = scip.lines(owner.path);
  const kind = declarationKind(
    [
      ...lines.slice(Math.max(0, owner.line - DECLARATION_LINES), owner.line),
      (lines[owner.line] ?? '').slice(0, startOf(scip, owner)),
    ].join('\n'),
  );
  if (!kind || !directMember(kind, sourceBetween(scip, owner, def))) return;
  return owner.symbol;
}

/**
 * Whether `read` is a member read (`x.m`, `x?.m`, `x!.m`) whose receiver SCIP declares as
 * `x: T` or `x?: T`, with `owner` the T it names there and nothing else after it.
 */
function onReceiverOf(scip: ScipText, read: Occ, owner: string): boolean {
  return scip.onLine(read.path, read.line).some((receiver) => {
    const between = receiver.rest.slice(receiver.text.length, -read.rest.length || undefined);
    if (!receiver.rest.endsWith(read.rest) || !/^\s*[?!]?\.\s*$/.test(between)) return false;
    return (scip.defs.get(receiver.symbol) ?? []).some((d) => {
      const colon = /^\s*\??\s*:\s*/.exec(d.rest.slice(d.text.length));
      if (!colon) return false;
      const type = d.rest.slice(d.text.length + colon[0].length);
      return scip
        .onLine(d.path, d.line)
        .some(
          (o) =>
            o.symbol === owner &&
            o.rest === type &&
            /^\s*([,)=;{<]|$)/.test(type.slice(o.text.length)),
        );
    });
  });
}

/** The `local_member` rule: see the top of this file. */
export function localMember({
  from,
  to,
  name,
  target,
  refs,
  scip,
}: Omit<CxxEdge, 'edge'> & { scip: ScipText }): boolean {
  if (from.path === to.path || ![...target].every((s) => s.startsWith(`${to.path} local `)))
    return false;
  const owners = [...target].flatMap((s) =>
    (scip.defs.get(s) ?? []).flatMap((d) => ownerOf(scip, d) ?? []),
  );
  return refs.some(
    (r) =>
      r.symbol.startsWith(`${from.path} local `) &&
      !scip.defs.has(r.symbol) &&
      names(r, name) &&
      owners.some((owner) => onReceiverOf(scip, r, owner)),
  );
}

/** What stands behind a name that is assigned to: `= 1`, `+= 1`, `??= 1`; not `== 1`, `<= 1` or `=>`. */
const ASSIGNED = /^\s*(?:\*\*|<<|>>>?|&&|\|\||\?\?|[-+*/%&|^])?=(?![=>])/;

/**
 * Whether SCIP has no opinion on what an edge writes: in the source its name is the key of an
 * object literal, which scip-typescript declares as a thing of its own (`status0:`) or calls a
 * local that nothing declares, and never as the member that it fills. Where the name is assigned
 * to as well (`x.status = 1`) SCIP says of what.
 */
export function literalKey({
  edge,
  from,
  name,
  scip,
}: Pick<CxxEdge, 'edge' | 'from' | 'name'> & { scip: ScipText }): boolean {
  if (edge.kind !== 'writes' || !/\.[cm]?tsx?$/.test(from.path)) return false;
  const uses = scip.inside(from).filter((o) => names(o, name));
  const after = (o: Occ) => o.rest.slice(o.text.length);
  const isKey = (o: Occ) =>
    /^\s*[:,}]/.test(after(o)) &&
    (o.def
      ? o.symbol.endsWith(':') // `status0:`, no member's `#status.`
      : o.symbol.startsWith(`${o.path} local `) && !scip.defs.has(o.symbol));
  return uses.some(isKey) && !uses.some((o) => ASSIGNED.test(after(o)));
}
