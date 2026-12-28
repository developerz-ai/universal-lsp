/**
 * What two graphs of the same files do not have in common, from `ulsp export --jsonl`: every symbol
 * and every edge with the lines it joins and all it says of itself. Node ids are each index's own.
 */
import { linesOf } from './big-lost.ts';

/** The nodes of both graphs by what they are; a number each, for a graph has a million ends. */
export class Places {
  private readonly ids = new Map<string, number>();
  private readonly texts: string[] = [];

  id(text: string): number {
    const known = this.ids.get(text);
    if (known !== undefined) return known;
    this.ids.set(text, this.texts.length);
    return this.texts.push(text) - 1;
  }

  text = (id: number): string => this.texts[id] ?? '?';
}

/** How many there are of each: one line may call a function twice. */
export interface Graph {
  files: Set<string>;
  nodes: Map<string, number>;
  edges: Map<string, number>;
}

const count = (of: Map<string, number>, key: string) => of.set(key, (of.get(key) ?? 0) + 1);

export async function graphOf(file: string, places: Places): Promise<Graph> {
  const out: Graph = { files: new Set(), nodes: new Map(), edges: new Map() };
  const at = new Map<number, number>();
  for await (const line of linesOf(file)) {
    const row = JSON.parse(line);
    if (row.type === 'node') {
      const place = places.id(`${row.path}:${row.line} ${row.kind} ${row.name}`);
      at.set(row.id, place);
      if (row.kind === 'file') out.files.add(row.path);
      count(out.nodes, `${place}`);
    } else {
      const { kind, provenance, candidates } = row;
      count(out.edges, `${at.get(row.from)} ${kind}/${provenance}/${candidates} ${at.get(row.to)}`);
    }
  }
  return out;
}

export interface Difference {
  /** In the first graph alone, and in the second alone, as a person reads them. */
  stale: string[];
  missing: string[];
}

export function differenceOf(synced: Graph, fresh: Graph, places: Places): Difference {
  const only = (a: Map<string, number>, b: Map<string, number>, text: (key: string) => string) =>
    [...a].flatMap(([key, n]) => Array(Math.max(0, n - (b.get(key) ?? 0))).fill(text(key)));
  const node = (key: string) => places.text(Number(key));
  const edge = (key: string) => {
    const [from, said, to] = key.split(' ');
    return `${node(from ?? '')} -${said}-> ${node(to ?? '')}`;
  };
  const side = (a: Graph, b: Graph) =>
    [...only(a.nodes, b.nodes, node), ...only(a.edges, b.edges, edge)].sort();
  return { stale: side(synced, fresh), missing: side(fresh, synced) };
}
