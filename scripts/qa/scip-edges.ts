/**
 * Certain-edge precision for `bin/qa scip`: of the graph edges ulsp calls certain
 * (`ulsp export --jsonl`, `"certain":true`), the share SCIP confirms. This is the
 * plan's >= 0.95 target (101 slices 10 and 18). Go-to-definition scores cannot stand in
 * for it: that request falls back to same-name guesses when the graph has no edge.
 *
 * An edge A -> B is right when the source of A (its lines; the whole file for a file
 * node) holds a reference to the symbol SCIP defines at B's name. An edge is one fact
 * per definition, not per call, so this is slightly generous. SCIP's locals count as
 * symbols here. Edges whose target SCIP defines nothing at are `unjudged`, not scored.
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
 * For C++ `adjusted` also leaves out the edges whose source was not compiled (`unseen`,
 * scip-cxx.ts), which `raw` counts wrong, and reports their number. Pure.
 */
import { type CxxEdge, CxxRules, isCxx } from './scip-cxx.ts';
import type { Encoding, ScipIndex } from './scip-decode.ts';
import { symbolKind } from './scip-score.ts';

const DEFINITION = 0x1;
/** Structure, history and test synthesis: not references SCIP could confirm. */
const NOT_REFERENCES = new Set(['contains', 'co_changes', 'defines', 'imports', 'tests']);

export interface GraphNode {
  id: number;
  kind: string;
  name: string;
  path: string;
  /** 1-based; 0 for a file node. */
  line: number;
  end_line: number;
}
export interface GraphEdge {
  from: number;
  to: number;
  kind: string;
  provenance: string;
  certain: boolean;
}
export interface Graph {
  nodes: Map<number, GraphNode>;
  edges: GraphEdge[];
}

export function parseGraph(jsonl: string): Graph {
  const graph: Graph = { nodes: new Map(), edges: [] };
  for (const line of jsonl.split('\n')) {
    if (!line) continue;
    const row = JSON.parse(line) as { type: string };
    if (row.type === 'node') {
      const node = row as unknown as GraphNode;
      graph.nodes.set(node.id, node);
    } else if (row.type === 'edge') graph.edges.push(row as unknown as GraphEdge);
  }
  return graph;
}

export interface Occ {
  path: string;
  line: number;
  symbol: string;
  def: boolean;
  /** The source from the occurrence's start to the end of its line. */
  rest: string;
  /** The source SCIP's range covers, as far as the end of its first line. */
  text: string;
}

/** The SCIP index as occurrences with their text. Locals are scoped to their file. */
export class ScipText {
  /** Each document's occurrences by line. */
  readonly byPath = new Map<string, Occ[]>();
  readonly defs = new Map<string, Occ[]>();
  private readonly defsAt = new Map<string, Occ[]>();
  private readonly split = new Map<string, string[]>();

  constructor(
    idx: ScipIndex,
    encoding: Encoding,
    private readonly source: ReadonlyMap<string, string>,
  ) {
    for (const d of idx.documents) {
      const lines = this.lines(d.path);
      const occs = d.occurrences
        .map((o) => {
          const line = lines[o.line] ?? '';
          return {
            path: d.path,
            line: o.line,
            symbol: o.symbol.startsWith('local ') ? `${d.path} ${o.symbol}` : o.symbol,
            def: (o.roles & DEFINITION) !== 0,
            rest: slice(line, encoding, o.character),
            text: slice(line, encoding, o.character, o.end ?? undefined),
          };
        })
        .sort((a, b) => a.line - b.line);
      this.byPath.set(d.path, occs);
      for (const o of occs) {
        if (!o.def) continue;
        push(this.defs, o.symbol, o);
        push(this.defsAt, `${o.path}:${o.line}`, o);
      }
    }
  }

  lines(path: string): string[] {
    let lines = this.split.get(path);
    if (!lines) {
      lines = (this.source.get(path) ?? '').split('\n');
      this.split.set(path, lines);
    }
    return lines;
  }

  /** The symbols SCIP defines at `node`'s name. */
  symbolsOf(node: GraphNode): Set<string> {
    const here = this.defsAt.get(`${node.path}:${node.line - 1}`) ?? [];
    return new Set(here.filter((o) => names(o, shortName(node.name))).map((o) => o.symbol));
  }

  /** Every occurrence inside `node`'s lines; the whole file for a file node. */
  inside(node: GraphNode): Occ[] {
    const all = this.byPath.get(node.path) ?? [];
    if (node.kind === 'file') return all;
    return all.slice(firstAt(all, node.line - 1), firstAt(all, node.end_line));
  }

  onLine(path: string, line: number): Occ[] {
    const all = this.byPath.get(path) ?? [];
    return all.slice(firstAt(all, line), firstAt(all, line + 1));
  }
}

/** The index of the first of `occs` (sorted) on `line` or later. */
function firstAt(occs: readonly Occ[], line: number): number {
  let [low, high] = [0, occs.length];
  while (low < high) {
    const mid = (low + high) >> 1;
    if ((occs[mid] as Occ).line < line) low = mid + 1;
    else high = mid;
  }
  return low;
}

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

function push<V>(map: Map<string, V[]>, key: string, value: V): void {
  const list = map.get(key);
  if (list) list.push(value);
  else map.set(key, [value]);
}

function slice(line: string, encoding: Encoding, start: number, end?: number): string {
  if (encoding === 'utf-8') return Buffer.from(line).subarray(start, end).toString();
  return encoding === 'utf-16' ? line.slice(start, end) : [...line].slice(start, end).join('');
}

/** `A::b`, `A.b` and `A#b` are all `b`. */
export const shortName = (name: string) => name.split(/::|[.#]/).findLast((p) => p) ?? name;

/**
 * Whether the occurrence spells `name`, sigils (`@x`, `:x`, `#x`, quotes) aside, and all
 * of it: Ruby's `ready?` is not `ready`, while TypeScript's optional `ready?` is, and only
 * the range tells them apart. A range may also cover less than the name (the `~` of a C++
 * destructor) or more (`@env = env`), so it is not compared whole.
 */
function names(o: Occ, name: string): boolean {
  const sigils = /^[@:#$'"`]+/;
  const want = name.replace(/^[@:#$]+/, '');
  const rest = o.rest.replace(sigils, '');
  if (!rest.startsWith(want) || /^[\p{L}\p{N}_$]/u.test(rest.slice(want.length))) return false;
  return !/^[?!=]/.test(o.text.replace(sigils, '').slice(want.length));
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
 * `Rack#Response#`; the class is the one at `Response`. Any other superclass expression
 * (`< Struct.new(:a)`) names no class here, and nothing after the path counts.
 */
function superclassOf(scip: ScipText, cls: string): string | null {
  const def = scip.defs.get(cls)?.[0];
  const line = def && scip.lines(def.path)[def.line];
  const path =
    line && /^\s*class\s[^<]*<\s*((?:::)?(?:[A-Z]\w*::)*)([A-Z]\w*)(?![\w.(:])/.exec(line);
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

/**
 * Whether SCIP keeps the target a local of its own file (scip-typescript: a member of a type
 * literal, `{ fetch?: F } & X`, or of a function type's return), and the source reads the
 * target's name as a local its own file never defines: the one member, named twice.
 */
function localMember({ from, to, name, target, refs, scip }: Judged): boolean {
  if (from.path === to.path || ![...target].every((s) => s.startsWith(`${to.path} local `)))
    return false;
  return refs.some(
    (r) => r.symbol.startsWith(`${from.path} local `) && !scip.defs.has(r.symbol) && names(r, name),
  );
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
    /** Edges each rule moved from wrong to right. */
    adjustments: Record<Adjustment, number>;
    /** Wrong in raw, not judged in adjusted: C++ in an #if branch SCIP never saw. */
    unseen: number;
    /** Wrong in both: SCIP mentions the target's name nowhere in the source. */
    silent: number;
    /** Of `silent`: the name is in the source, and SCIP recorded something else on its line. */
    noAnswer: number;
    /** Not scored: SCIP defines nothing at the target. */
    unjudged: number;
  };
  /** Candidate edges, raw: guesses, held to no target. */
  candidate: EdgeScore;
}

export interface WrongEdge {
  cause: string;
  example: string;
}

const scoreOf = (right: number, judged: number): EdgeScore => ({
  judged,
  right,
  precision: judged === 0 ? 0 : right / judged,
});

/** What SCIP says the target's name means in the source, for a wrong edge. */
function wrongEdge(scip: ScipText, e: GraphEdge, from: GraphNode, to: GraphNode): WrongEdge {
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
    cause: `${e.kind}/${e.provenance} to a ${to.kind}; ${means}`,
    example:
      `${at} ${from.name || '(file)'} -> ${to.name} ${to.path}:${to.line}` +
      `${def ? `, SCIP ${def.path}:${def.line + 1}` : ''}${text ? ` | ${text}` : ''}`,
  };
}

/** Score every reference edge between two indexed documents, and describe the wrong ones. */
export function scoreEdges(
  graph: Graph,
  scip: ScipText,
): { scores: EdgeScores; wrong: WrongEdge[]; noAnswer: WrongEdge[] } {
  const adjustments: Record<Adjustment, number> = {
    constructor: 0,
    module_function: 0,
    inherited_ivar: 0,
    local_member: 0,
    own_class: 0,
    using: 0,
    impl: 0,
  };
  const wrong: WrongEdge[] = [];
  const noAnswer: WrongEdge[] = [];
  const cxx = new CxxRules(graph.nodes.values(), scip);
  let [judged, right, unseen, silent, unjudged, guesses, guessed] = [0, 0, 0, 0, 0, 0, 0];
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
    const refs = scip.inside(from).filter((o) => !o.def);
    const hit = refs.some((o) => target.has(o.symbol));
    if (!e.certain) {
      guesses++;
      if (hit) guessed++;
      continue;
    }
    judged++;
    if (hit) {
      right++;
      continue;
    }
    const name = shortName(to.name.replace(/<.*/, ''));
    const one: Judged = { edge: e, from, to, name, target, refs, scip, cxx };
    if (isCxx(target) && cxx.unseen(one)) {
      unseen++;
      continue;
    }
    const rule = (Object.keys(ADJUSTMENTS) as Adjustment[]).find((k) =>
      ADJUSTMENTS[k].accepts(one),
    );
    if (rule) {
      adjustments[rule]++;
      continue;
    }
    const w = wrongEdge(scip, e, from, to);
    if (w.cause.endsWith('(silent)')) {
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
        adjustments,
        unseen,
        silent,
        noAnswer: noAnswer.length,
        unjudged,
      },
      candidate: scoreOf(guessed, guesses),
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
