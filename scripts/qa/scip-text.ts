/**
 * The SCIP index and the ulsp graph as `bin/qa scip` reads them: occurrences with the
 * source text they cover, and the graph export. What scip-edges.ts and its language rules
 * share. Pure.
 */
import type { Encoding, ScipIndex } from './scip-decode.ts';

const DEFINITION = 0x1;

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
  /** How many definitions the use may mean: 0 where the engine picked one. */
  candidates: number;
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
    private readonly idx: ScipIndex,
    private readonly encoding: Encoding,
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

  /** The word written at a place of the index, `~` of a destructor included. */
  wordAt({ path, line, character }: { path: string; line: number; character: number }) {
    return /^~?\w+/.exec(slice(this.lines(path)[line] ?? '', this.encoding, character))?.[0];
  }

  /**
   * Whether the name at `path:line:character` is text: a test's title, `it("adds", ...)`, which
   * is a definition to ulsp and has no symbol in SCIP.
   */
  isTitle(place: string): boolean {
    const [, path = '', line, character] = /^(.*):(\d+):(\d+)$/.exec(place) ?? [];
    const from = Math.max(Number(character) - 1, 0);
    const text = slice(this.lines(path)[Number(line)] ?? '', this.encoding, from, from + 2);
    return /["'`]/.test(text);
  }

  /** The symbols SCIP defines at `node`'s name. */
  symbolsOf(node: GraphNode): Set<string> {
    const here = this.defsAt.get(`${node.path}:${node.line - 1}`) ?? [];
    return new Set(here.filter((o) => names(o, shortName(node.name))).map((o) => o.symbol));
  }

  /**
   * Whether `node` implements or overrides one of `targets`, itself or through another, as
   * SCIP says it: `silent` where it defines `node` and has no such relation of it.
   */
  implementsOne(node: GraphNode, targets: ReadonlySet<string>): boolean | 'silent' {
    const open = [...this.symbolsOf(node)];
    const seen = new Set<string>();
    for (let s = open.pop(); s !== undefined; s = open.pop()) {
      for (const up of this.idx.implementations?.get(s) ?? []) {
        if (targets.has(up)) return true;
        if (!seen.has(up)) open.push(up);
        seen.add(up);
      }
    }
    return seen.size === 0 ? 'silent' : false;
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

export function push<V>(map: Map<string, V[]>, key: string, value: V): void {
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
export function names(o: Occ, name: string): boolean {
  const sigils = /^[@:#$'"`]+/;
  const want = name.replace(/^[@:#$]+/, '');
  const rest = o.rest.replace(sigils, '');
  if (!rest.startsWith(want) || /^[\p{L}\p{N}_$]/u.test(rest.slice(want.length))) return false;
  return !/^[?!=]/.test(o.text.replace(sigils, '').slice(want.length));
}
