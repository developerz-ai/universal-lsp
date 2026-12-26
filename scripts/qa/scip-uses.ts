/**
 * How many uses ulsp proves: of the references SCIP has to a definition that ulsp has too,
 * those that an edge covers, by the kind of what is used. scip-edges.ts asks the opposite, how
 * many edges SCIP confirms; a use without an edge lowers no precision, and
 * `textDocument/definition` may still answer it by syntax. Pure.
 */
import { type Graph, type GraphNode, push, type ScipText } from './scip-text.ts';

export interface UseScore {
  /** The kind of the definition, as ulsp says it. */
  kind: string;
  /** References SCIP has. */
  uses: number;
  /** Covered by a certain edge. */
  certain: number;
  /** Covered by a candidate alone. */
  candidate: number;
}

const covers = (node: GraphNode, line: number) => node.line - 1 <= line && line < node.end_line;

export function scoreUses(graph: Graph, scip: ScipText): UseScore[] {
  const inFile = new Map<string, GraphNode[]>();
  const defined = new Map<string, GraphNode[]>();
  for (const node of graph.nodes.values()) {
    if (node.kind === 'file') continue;
    push(inFile, node.path, node);
    if (scip.byPath.has(node.path)) for (const s of scip.symbolsOf(node)) push(defined, s, node);
  }
  const edgesTo = new Map<string, Array<{ from: GraphNode; certain: boolean }>>();
  for (const e of graph.edges) {
    const from = graph.nodes.get(e.from);
    if (from) push(edgesTo, `${e.to} ${from.path}`, { from, certain: e.certain });
  }
  const scores = new Map<string, UseScore>();
  for (const [path, occurrences] of scip.byPath) {
    const around = inFile.get(path) ?? [];
    for (const o of occurrences) {
      const targets = o.def ? undefined : defined.get(o.symbol);
      if (!targets) continue;
      // The file's own edges are what stands outside every definition, its imports first.
      const inside = around.some((node) => covers(node, o.line));
      const edges = targets
        .flatMap((t) => edgesTo.get(`${t.id} ${path}`) ?? [])
        .filter(({ from }) => (from.kind === 'file' ? !inside : covers(from, o.line)));
      const { kind } = targets[0] as GraphNode;
      const score = scores.get(kind) ?? { kind, uses: 0, certain: 0, candidate: 0 };
      score.uses++;
      if (edges.some((e) => e.certain)) score.certain++;
      else if (edges.length) score.candidate++;
      scores.set(kind, score);
    }
  }
  return [...scores.values()].sort((a, b) => b.uses - a.uses);
}

/** One row per kind, and all of them. */
export function useRows(
  scores: readonly UseScore[],
): Array<[string, number, string, string, string]> {
  const all = { kind: 'all', uses: 0, certain: 0, candidate: 0 };
  for (const s of scores) {
    all.uses += s.uses;
    all.certain += s.certain;
    all.candidate += s.candidate;
  }
  const of = (n: number, uses: number) => (uses ? `${((n / uses) * 100).toFixed(1)}%` : '—');
  return [...scores, all].map((s) => [
    s.kind,
    s.uses,
    of(s.certain, s.uses),
    of(s.candidate, s.uses),
    of(s.uses - s.certain - s.candidate, s.uses),
  ]);
}
