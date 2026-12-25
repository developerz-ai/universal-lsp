/**
 * Certain-edge precision for `bin/qa scip`: of the graph edges ulsp calls certain
 * (`ulsp export --jsonl`, `"certain":true`), the share SCIP confirms. The plan's target is
 * >= 0.95 (101 slices 10 and 18). Go-to-definition scores cannot stand in
 * for it: that request falls back to same-name guesses when the graph has no edge.
 *
 * An edge A -> B is right when the source of A (its lines; the whole file for a file
 * node) holds a reference to the symbol SCIP defines at B's name. An edge is one fact
 * per definition, not per call, so this is slightly generous. SCIP's locals count as
 * symbols here. Edges whose target SCIP defines nothing at are `unjudged`, not scored. An
 * `overrides` edge names nothing in the source: SCIP's own relation says whether it is
 * right. A method SCIP has none for overrides nothing, which is wrong, but where SCIP is
 * known not to say (`unrelated`), and there the edge is `unjudged`.
 *
 * `raw` applies that rule alone. `adjusted` also accepts the edges in ADJUSTMENTS: only
 * places where SCIP and ulsp give one declaration two names, recognised from the SCIP
 * symbol or the declaring line, never from the edge looking plausible. An edge whose name
 * SCIP never mentions in the source (`silent`) stays wrong in both numbers: of rack's
 * 30, 18 were calls in a mixin tied for certain to one of its two includers.
 * `noAnswer` is the part of `silent` where the name is in the source, on a line SCIP
 * recorded something else on: it read the line and left that name out, which proves
 * nothing either way. Listed for a reader, and still counted wrong.
 *
 * `opinion`, for an index of scip-clang alone, leaves out the edges SCIP says nothing of,
 * `silent` and `unseen`: they are not judged there, which is not to say right. It is what is
 * left of `adjusted`: its right edges against those SCIP has another symbol for. How many
 * go without an opinion is gated beside it (scip-score.ts), or an engine wrong only where
 * SCIP is silent, as with rack's 18, would pass; read some now and then (scip-sample.ts).
 *
 * For C++ `adjusted` also leaves out the edges whose source was not compiled (`unseen`,
 * scip-cxx.ts), which `raw` counts wrong, and reports their number. `outsideMacros` is
 * `raw` without the edges whose name is in the source only in the text of a `#define`, C
 * and C++ alone, `macroConfirmed` and `macroBody`: SCIP records what is in the text of a
 * macro where that is expanded, so mostly nothing for one that is never used. Pure.
 */
import { type CxxEdge, CxxRules, isCxx, withoutArguments } from './scip-cxx.ts';
import { ownAttribute } from './scip-python.ts';
import { symbolKind } from './scip-score.ts';
import {
  type Graph,
  type GraphEdge,
  type GraphNode,
  names,
  push,
  type ScipText,
  shortName,
} from './scip-text.ts';
import { literalKey, localMember } from './scip-ts.ts';

/** Structure, history and test synthesis: not references SCIP could confirm. */
const NOT_REFERENCES = new Set(['contains', 'co_changes', 'defines', 'imports', 'tests']);

/** Where `name` is written in `node` on a line SCIP recorded something else on. */
function noAnswerAt(scip: ScipText, node: GraphNode, name: string): string | null {
  const word = new RegExp(
    `(?<![\\p{L}\\p{N}_@$])${name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}(?![\\p{L}\\p{N}_$])`,
    'u',
  );
  const lines = scip.lines(node.path);
  const line = scip
    .inside(node)
    .map((o) => o.line)
    .find((l) => word.test(lines[l] ?? ''));
  return line === undefined ? null : `${node.path}:${line + 1}`;
}

/** The symbol a constructor belongs to (`…/C#`), or null. */
const constructed = (symbol: string) => /^(.*#)`<constructor>`\(\+?\d*\)\.$/.exec(symbol)?.[1];

/** The instance method a module's own `f` copies: `…<Class:M>#f().` to `…M#f().`, or null. */
function instanceMethod(symbol: string): string | null {
  const own = /^(.*)`<Class:([^`>]+)>`#([^#]+)$/.exec(symbol);
  return own && `${own[1]}${own[2]}#${own[3]}`;
}

/** `[class, name]` of an instance variable's symbol (`…C#\`@x\`.`), or null. */
const ivar = (symbol: string) => /^(.*#)`(@[^`]+)`\.$/.exec(symbol)?.slice(1, 3) ?? null;

/**
 * The class `cls` (`…C#`) inherits from: the reference SCIP records at the last name of
 * the constant path after its `<`. `< Rack::Response` records `Rack#` then
 * `Rack#Response#`; the class is the one at `Response`. The path must be the whole
 * expression, up to `;`, a comment or the line's end: any other (`< Struct.new(:a)`,
 * `< Base && Other`, `< Factory[0]`) names no class here.
 */
function superclassOf(scip: ScipText, cls: string): string | null {
  const def = scip.defs.get(cls)?.[0];
  const line = def && scip.lines(def.path)[def.line];
  const path =
    line && /^\s*class\s[^<]*<\s*((?:::)?(?:[A-Z]\w*::)*)([A-Z]\w*)(?=\s*(?:[;#]|$))/.exec(line);
  if (!def || !line || !path) return null;
  // Where the last name starts, as `rest` (the line from the occurrence on) measures it.
  const last = line.length - (path.index + path[0].length - (path[2] as string).length);
  return (
    scip
      .onLine(def.path, def.line)
      .find((o) => !o.def && o.symbol.endsWith('#') && o.rest.length === last)?.symbol ?? null
  );
}

/**
 * Whether the `@x` SCIP files under the reading class `cls`, which SCIP declares nowhere,
 * is the `@x` of a class `cls` inherits from: one variable of the object, two names.
 */
function inheritedIvar(scip: ScipText, read: string, target: ReadonlySet<string>): boolean {
  const [cls, name] = ivar(read) ?? [];
  if (!cls || scip.defs.has(read)) return false;
  const seen = new Set<string>();
  for (let up = superclassOf(scip, cls); up && !seen.has(up); up = superclassOf(scip, up)) {
    seen.add(up);
    if (target.has(`${up}\`${name}\`.`)) return true;
  }
  return false;
}

/** One edge, as the rules below see it. */
interface Judged extends CxxEdge {
  scip: ScipText;
  cxx: CxxRules;
}

/** `text` without the name it starts with and that name's own `<…>`, brackets balanced. */
function afterPath(text: string): string {
  const rest = text.replace(/^\w+/, '');
  if (!rest.startsWith('<')) return rest;
  if (rest.includes('{')) return ''; // in a const argument `<` may be an operator: no credit
  let depth = 0;
  for (const { 0: bracket, index } of rest.matchAll(/->|[<>]/g)) {
    if (bracket === '->') continue; // `Fn() -> T` closes nothing
    depth += bracket === '<' ? 1 : -1;
    if (depth === 0) return rest.slice(index + 1);
  }
  return ''; // closes on a later line
}

/**
 * Whether the type's own file has an `impl Trait for Type` line on which SCIP records the
 * target as that trait and the source as that type. A bound (`impl<T: Trait> Other for
 * Type`) is no implementation of it.
 */
function implemented({ from, target, scip }: Judged): boolean {
  const type = scip.symbolsOf(from);
  return (scip.byPath.get(from.path) ?? []).some((trait) => {
    if (!target.has(trait.symbol) || !trait.symbol.startsWith('rust-analyzer ')) return false;
    if (!/^\s*(unsafe\s+)?impl\b/.test(scip.lines(trait.path)[trait.line] ?? '')) return false;
    return scip.onLine(trait.path, trait.line).some((o) => {
      if (!type.has(o.symbol) || !trait.rest.endsWith(o.rest)) return false;
      // `Trait<Args> for path::`, nothing else: `Wrapper<Type>` is another type.
      const between = trait.rest.slice(0, trait.rest.length - o.rest.length);
      return /^\s+for\s+(\w+::)*$/.test(afterPath(between));
    });
  });
}

/**
 * The differences in naming that `adjusted` accepts. Each takes the target's SCIP
 * symbols and the references in the source. Add one only for a declaration SCIP and ulsp
 * name differently, with the count it covers in the PR; never for an engine error.
 */
export const ADJUSTMENTS = {
  constructor: {
    rule: '`new C()` names the constructor in SCIP and the class in ulsp',
    accepts: ({ target, refs }: Judged) =>
      refs.some((r) => target.has(constructed(r.symbol) ?? '')),
  },
  module_function: {
    rule: 'Ruby `module_function :f` is a second definition in SCIP, the `def f` in ulsp',
    accepts: ({ target, refs, scip }: Judged) =>
      refs.some(
        (r) =>
          target.has(instanceMethod(r.symbol) ?? '') &&
          scip.defs
            .get(r.symbol)
            ?.some((d) => /^\s*module_function\s+:/.test(scip.lines(d.path)[d.line] ?? '')),
      ),
  },
  inherited_ivar: {
    rule: "Ruby: SCIP files an inherited `@x` under the class that reads it, ulsp under the superclass's assignment",
    accepts: ({ target, refs, scip }: Judged) =>
      refs.some((r) => inheritedIvar(scip, r.symbol, target)),
  },
  local_member: {
    rule: 'TypeScript: SCIP keeps a member of a type literal local to its file, so another file reads it as a local it never defines',
    accepts: localMember,
  },
  own_attribute: {
    rule: 'Python: `self.x = v` that defines `x` is one definition in SCIP, and in ulsp a write as well',
    accepts: ownAttribute,
  },
  own_class: {
    rule: "C++: a class's own name inside its body, where SCIP records nothing",
    accepts: (e: Judged) => isCxx(e.target) && e.cxx.ownClass(e),
  },
  using: {
    rule: 'C++: SCIP names the using-declaration, which declares the target',
    accepts: (e: Judged) => isCxx(e.target) && e.cxx.using(e),
  },
  impl: {
    rule: 'Rust `impl Trait for Type`: SCIP has both names on that line, outside the type ulsp draws the edge from',
    accepts: (e: Judged) => e.edge.kind === 'extends' && implemented(e),
  },
} as const;
export type Adjustment = keyof typeof ADJUSTMENTS;

export interface EdgeScore {
  judged: number;
  right: number;
  precision: number;
}
export interface EdgeScores {
  certain: {
    raw: EdgeScore;
    adjusted: EdgeScore;
    /** `raw` without the edges in the text of a macro, confirmed or not. */
    outsideMacros: EdgeScore;
    /** C++: `adjusted` without the `silent` edges. Null for every other indexer. */
    opinion: EdgeScore | null;
    /** Edges each rule moved from wrong to right. */
    adjustments: Record<Adjustment, number>;
    /** Wrong in raw, not judged in adjusted: C++ in an #if branch SCIP never saw. */
    unseen: number;
    /** Wrong in both: every use is in the text of a macro, and SCIP does not confirm it. */
    macroBody: number;
    /** Right in both: every use is in the text of a macro, and SCIP confirms it. */
    macroConfirmed: number;
    /** Wrong in both: SCIP mentions the target's name nowhere in the source. */
    silent: number;
    /** Of `silent`: the name is in the source, and SCIP recorded something else on its line. */
    noAnswer: number;
    /** Not scored: SCIP defines nothing at the target. */
    unjudged: number;
    /** Not scored, TypeScript: a write by an object literal's key (scip-ts.ts literalKey). */
    literalKeys: number;
  };
  /** Candidate edges, raw: guesses, held to no target. */
  candidate: EdgeScore;
  /** Of those, the ones to the only definition here that has the name. */
  alone: EdgeScore;
}

export interface WrongEdge {
  cause: string;
  example: string;
}
/** A certain edge SCIP does not confirm, with what a reader needs to judge it. */
export interface Unconfirmed extends WrongEdge {
  /** `a.cc:3 f -calls-> function g b.h:7`: the same for the same edge in any run. */
  id: string;
  /** SCIP never mentions the target's name in the source. */
  silent: boolean;
  /** Every use of the name is in the text of a `#define`. */
  macroText: boolean;
  /** The lines of the source that name the target, and the line it is defined on. */
  text: string[];
}

const scoreOf = (right: number, judged: number): EdgeScore => ({
  judged,
  right,
  precision: judged === 0 ? 0 : right / judged,
});

/** What SCIP says the target's name means in the source, for a wrong edge. */
function wrongEdge(
  scip: ScipText,
  e: GraphEdge,
  from: GraphNode,
  to: GraphNode,
): WrongEdge & { silent: boolean } {
  // The source's own definition (`def call` for a call to another `call`) and a write of
  // the target say nothing about what the name means where the edge was read.
  const own = new Set([...scip.symbolsOf(from), ...scip.symbolsOf(to)]);
  const same = scip.inside(from).filter((o) => names(o, shortName(to.name)) && !own.has(o.symbol));
  const seen = same.find((o) => !o.def) ?? same[0];
  const def = seen && scip.defs.get(seen.symbol)?.[0];
  const means = !seen
    ? 'SCIP never mentions the name there (silent)'
    : !def
      ? 'SCIP: an external symbol'
      : / local \S+$/.test(seen.symbol)
        ? 'SCIP: a local or parameter'
        : `SCIP: another ${symbolKind(seen.symbol)}`;
  const at = `${from.path}:${seen ? seen.line + 1 : Math.max(from.line, 1)}`;
  const text = seen ? (scip.lines(seen.path)[seen.line] ?? '').trim().slice(0, 80) : '';
  return {
    silent: !seen,
    cause: `${e.kind}/${e.provenance} to a ${to.kind}; ${means}`,
    example:
      `${at} ${from.name || '(file)'} -> ${to.name} ${to.path}:${to.line}` +
      `${def ? `, SCIP ${def.path}:${def.line + 1}` : ''}${text ? ` | ${text}` : ''}`,
  };
}

/** Up to two lines of `from` that name the target, and the target's own. */
function linesOf(scip: ScipText, from: GraphNode, to: GraphNode, name: string): string[] {
  const at = (path: string, line: number) =>
    `${path}:${line} | ${(scip.lines(path)[line - 1] ?? '').trim().slice(0, 120)}`;
  const word = new RegExp(`(?<![\\w~])${name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&')}(?!\\w)`);
  const [first, end] =
    from.kind === 'file' ? [1, scip.lines(from.path).length] : [from.line, from.end_line];
  const uses: string[] = [];
  for (let line = first; line <= end && uses.length < 2; line++)
    if (
      word.test(scip.lines(from.path)[line - 1] ?? '') &&
      !(from.path === to.path && line === to.line)
    )
      uses.push(at(from.path, line));
  return [...uses, `target ${at(to.path, to.line)}`];
}

/**
 * Whether SCIP's silence about what the method `from` overrides says nothing: it does not
 * define `from`, or is no scip-clang, or is one and a class of the two is a template's. Of
 * the methods of plain classes scip-clang has every relation (fmt 49 of 49, one of ours 25).
 */
function unrelated(scip: ScipText, cxx: CxxRules, from: GraphNode, to: GraphNode): boolean {
  const own = scip.symbolsOf(from);
  return !isCxx(own) || cxx.inTemplate(from) || cxx.inTemplate(to);
}

/** Score every reference edge between two indexed documents, and describe the wrong ones. */
export function scoreEdges(
  graph: Graph,
  scip: ScipText,
): { scores: EdgeScores; wrong: Unconfirmed[]; noAnswer: WrongEdge[] } {
  const adjustments: Record<Adjustment, number> = {
    constructor: 0,
    module_function: 0,
    inherited_ivar: 0,
    local_member: 0,
    own_attribute: 0,
    own_class: 0,
    using: 0,
    impl: 0,
  };
  const wrong: Unconfirmed[] = [];
  const noAnswer: WrongEdge[] = [];
  const cxx = new CxxRules(graph.nodes.values(), scip);
  let [judged, right, unseen, macroBody, macroConfirmed] = [0, 0, 0, 0, 0];
  let clang = false;
  let [silent, unjudged, guesses, guessed, alone, aloneRight] = [0, 0, 0, 0, 0, 0];
  let literalKeys = 0;
  for (const e of graph.edges) {
    const from = graph.nodes.get(e.from);
    const to = graph.nodes.get(e.to);
    if (!from || !to || to.kind === 'file' || NOT_REFERENCES.has(e.kind)) continue;
    if (!scip.byPath.has(from.path) || !scip.byPath.has(to.path)) continue;
    const target = scip.symbolsOf(to);
    if (target.size === 0) {
      if (e.certain) unjudged++;
      continue;
    }
    const overrides = e.kind === 'overrides' ? scip.implementsOne(from, target) : undefined;
    if (overrides === 'silent' && unrelated(scip, cxx, from, to)) {
      if (e.certain) unjudged++;
      continue;
    }
    const refs = scip.inside(from).filter((o) => !o.def);
    const hit =
      overrides === undefined ? refs.some((o) => target.has(o.symbol)) : overrides === true;
    if (!e.certain) {
      guesses++;
      if (hit) guessed++;
      if (e.candidates === 1) {
        alone++;
        if (hit) aloneRight++;
      }
      continue;
    }
    const name = shortName(withoutArguments(to.name));
    if (!hit && literalKey({ edge: e, from, name, scip })) {
      literalKeys++;
      continue;
    }
    judged++;
    clang ||= isCxx(target);
    const one: Judged = { edge: e, from, to, name, target, refs, scip, cxx };
    if (hit) {
      right++;
      if (isCxx(target) && cxx.macroBody(one)) macroConfirmed++;
      continue;
    }
    if (isCxx(target) && cxx.unseen(one)) {
      unseen++;
      continue;
    }
    const macroText = isCxx(target) && cxx.macroBody(one);
    if (macroText) macroBody++;
    const rule = (Object.keys(ADJUSTMENTS) as Adjustment[]).find((k) =>
      ADJUSTMENTS[k].accepts(one),
    );
    if (rule) {
      adjustments[rule]++;
      continue;
    }
    const w = {
      ...wrongEdge(scip, e, from, to),
      id: `${from.path}:${from.line} ${from.name} -${e.kind}-> ${to.kind} ${to.name} ${to.path}:${to.line}`,
      macroText,
      text: linesOf(scip, from, to, name),
    };
    if (w.silent) {
      silent++;
      const at = noAnswerAt(scip, from, shortName(to.name));
      if (at) noAnswer.push({ cause: `${to.name} ${to.path}:${to.line}`, example: at });
    }
    wrong.push(w);
  }
  const moved = Object.values(adjustments).reduce((a, b) => a + b, 0);
  return {
    scores: {
      certain: {
        raw: scoreOf(right, judged),
        adjusted: scoreOf(right + moved, judged - unseen),
        outsideMacros: scoreOf(right - macroConfirmed, judged - macroBody - macroConfirmed),
        opinion: clang ? scoreOf(right + moved, judged - unseen - silent) : null,
        adjustments,
        unseen,
        macroBody,
        macroConfirmed,
        silent,
        noAnswer: noAnswer.length,
        unjudged,
        literalKeys,
      },
      candidate: scoreOf(guessed, guesses),
      alone: scoreOf(aloneRight, alone),
    },
    wrong,
    noAnswer,
  };
}

/** Causes by count, most first, each with its first `n` examples. */
export function ranked(
  rows: readonly WrongEdge[],
  n = 3,
): Array<{ cause: string; count: number; examples: string[] }> {
  const causes = new Map<string, string[]>();
  for (const r of rows) push(causes, r.cause, r.example);
  return [...causes]
    .map(([cause, all]) => ({ cause, count: all.length, examples: all.slice(0, n) }))
    .sort((a, b) => b.count - a.count);
}
