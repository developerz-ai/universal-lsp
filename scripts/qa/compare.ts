/**
 * Turns ulsp and codegraph answers into comparable sets (plan 101 slice 22,
 * §Differential). Two granularities, because the tools name symbols differently:
 *   symbol key  `path#shortName` (ulsp's `A::b` and codegraph's `b` meet at `b`)
 *   file key    `path` — robust to naming, coarser.
 * Pure: the differential runner feeds it parsed JSON.
 */
import { jaccard, only } from './lib/stats.ts';
import { at, list } from './lib/ulsp.ts';

export interface Reached {
  symbols: Set<string>;
  files: Set<string>;
}

/** Last segment of a qualified name: `ns::A::b`, `A.b`, `A#b` → `b`. */
export function shortName(name: string): string {
  return (
    name
      .split(/::|\.|#/)
      .filter(Boolean)
      .at(-1) ?? name
  );
}

function reached(entries: Array<{ path: unknown; name: unknown }>, exclude?: string): Reached {
  const out: Reached = { symbols: new Set(), files: new Set() };
  for (const e of entries) {
    if (typeof e.path !== 'string' || !e.path) continue;
    out.files.add(e.path);
    if (typeof e.name === 'string' && e.name) {
      const key = `${e.path}#${shortName(e.name)}`;
      if (key !== exclude) out.symbols.add(key);
    }
  }
  return out;
}

export type QueryKind = 'callers' | 'callees' | 'impact' | 'search';

/** ulsp `--json` data for one query kind → reached set. File-kind entries count only as files. */
export function fromUlsp(kind: QueryKind, data: unknown, subject?: string): Reached {
  const key =
    kind === 'callers'
      ? 'incoming'
      : kind === 'callees'
        ? 'outgoing'
        : kind === 'impact'
          ? 'dependents'
          : 'hits';
  return reached(
    list(at(data, key)).map((e) => ({
      path: e.path,
      name: e.kind === 'file' ? undefined : e.name,
    })),
    subject,
  );
}

/** codegraph `--json` output for one query kind → reached set. */
export function fromCodegraph(kind: QueryKind, json: unknown, subject?: string): Reached {
  const rows =
    kind === 'search'
      ? list(json).map((r) => (r.node ?? {}) as Record<string, unknown>)
      : list(at(json, kind === 'impact' ? 'affected' : kind));
  return reached(
    rows.map((e) => ({ path: e.filePath, name: e.kind === 'file' ? undefined : e.name })),
    subject,
  );
}

export interface Comparison {
  symbolJaccard: number;
  fileJaccard: number;
  oursOnly: string[];
  theirsOnly: string[];
  ours: number;
  theirs: number;
}

export function compare(ours: Reached, theirs: Reached): Comparison {
  return {
    symbolJaccard: jaccard(ours.symbols, theirs.symbols),
    fileJaccard: jaccard(ours.files, theirs.files),
    oursOnly: only(ours.symbols, theirs.symbols),
    theirsOnly: only(theirs.symbols, ours.symbols),
    ours: ours.symbols.size,
    theirs: theirs.symbols.size,
  };
}

/** Parse codegraph's `--json` stdout; a "not found" line is an empty answer, not an error. */
export function parseCodegraph(stdout: string): unknown | null {
  const start = stdout.search(/[[{]/);
  if (start < 0) return null;
  try {
    return JSON.parse(stdout.slice(start));
  } catch {
    return null;
  }
}
