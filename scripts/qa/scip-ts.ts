/**
 * What `adjusted` certain-edge precision (scip-edges.ts) allows scip-typescript alone:
 * `local_member`. scip-typescript keeps a member of a type literal (`{ fetch?: F } & X`) a
 * local of its file, so another file reads it as a local of its own that it never defines.
 * That read is the target only when SCIP itself ties the two: the read is a member read on
 * a receiver SCIP declares as `x: T`, T is the declaration the target sits under, and the
 * target is a member of T's own literal, not of one nested in it. A shared name alone is no
 * evidence: two type literals may both have a `fetch`.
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
 * Whether the source from a type's name to its member opens the type's literal and stays in
 * it, one `{` deep and inside no `<…>`: `type O<T> = { m` and `{ a: 1 } & { m` are; `{ n: { m`,
 * `Array<{ m`, and `{ a: 1 }\nf({ m` are not.
 */
function directMember(text: string): boolean {
  let [braces, angles, opened] = [0, 0, false];
  for (const [c] of text.replaceAll('=>', '').matchAll(/[{}<>]/g)) {
    if (c === '<' || c === '>') angles += c === '<' ? 1 : -1;
    else {
      braces += c === '{' ? 1 : -1;
      if (opened && braces === 0) return false;
      opened = true;
    }
  }
  return braces === 1 && angles === 0;
}

/** `owner` and its symbol, when `def` is a direct member of the type SCIP declares it under. */
function ownerOf(scip: ScipText, def: Occ): string | undefined {
  const owner = declaredUnder(scip, def);
  if (!owner?.symbol.endsWith('#') || !directMember(sourceBetween(scip, owner, def))) return;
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
