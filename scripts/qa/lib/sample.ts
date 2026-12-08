/**
 * Picks the symbols QA asks about, automatically and reproducibly: seed words from
 * the repo's own file names → `ulsp search` → `ulsp symbol` for PageRank → the top
 * N. No hand-written per-repo symbol lists to rot.
 */
import { basename } from 'node:path';

import { fnv1a } from './stats.ts';
import { at, type Ctx, list, num, ulsp } from './ulsp.ts';
import { languageOf } from './workspace.ts';

/** Too generic to rank anything: every repo has them. */
const STOP = new Set([
  'index',
  'test',
  'tests',
  'spec',
  'main',
  'utils',
  'util',
  'types',
  'init',
  'mod',
  'lib',
  'helpers',
  'common',
  'base',
  'setup',
  'conftest',
  'config',
  'constants',
]);

const SYMBOL_KINDS = new Set([
  'function',
  'method',
  'class',
  'struct',
  'interface',
  'trait',
  'enum',
  'module',
  'type',
]);

/** The K most frequent identifier words in source file names (ties broken by hash). */
export function seedWords(files: string[], k: number): string[] {
  const counts = new Map<string, number>();
  for (const f of files) {
    if (!languageOf(f)) continue;
    const stem = basename(f).replace(/\.[^.]+$/, '');
    for (const raw of stem.split(/[^A-Za-z0-9]+|(?<=[a-z])(?=[A-Z])/)) {
      const w = raw.toLowerCase();
      if (w.length < 4 || STOP.has(w) || /\d/.test(w)) continue;
      counts.set(w, (counts.get(w) ?? 0) + 1);
    }
  }
  return [...counts.entries()]
    .sort((a, b) => b[1] - a[1] || fnv1a(a[0]) - fnv1a(b[0]))
    .slice(0, k)
    .map(([w]) => w);
}

export interface Picked {
  handle: string;
  name: string;
  path: string;
  kind: string;
  line: number;
  pagerank: number;
  incoming: number;
  outgoing: number;
}

export function pickTop(cands: Picked[], n: number): Picked[] {
  const seen = new Set<string>();
  return [...cands]
    .sort(
      (a, b) =>
        b.pagerank - a.pagerank || b.incoming - a.incoming || (a.handle < b.handle ? -1 : 1),
    )
    .filter((c) => {
      if (seen.has(c.handle)) return false;
      seen.add(c.handle);
      return true;
    })
    .slice(0, n);
}

/** Search hits → distinct symbol candidates in first-seen order. */
export function candidatesFrom(hitLists: Record<string, unknown>[][], max: number): string[] {
  const out: string[] = [];
  for (const hits of hitLists) {
    for (const h of hits) {
      const handle = h.handle;
      if (typeof handle !== 'string' || !SYMBOL_KINDS.has(String(h.kind))) continue;
      if (!out.includes(handle)) out.push(handle);
      if (out.length >= max) return out;
    }
  }
  return out;
}

export interface Sample {
  words: string[];
  picked: Picked[];
  /** CLI calls made while sampling, for the latency table. */
  callMs: number[];
  problems: string[];
}

export async function sampleSymbols(ctx: Ctx, files: string[], n: number): Promise<Sample> {
  const words = seedWords(files, 5);
  const callMs: number[] = [];
  const problems: string[] = [];
  const hitLists: Record<string, unknown>[][] = [];
  for (const w of words) {
    const c = await ulsp(ctx, 'search', [w, '--limit', '10']);
    callMs.push(c.timed.ms);
    if (c.problem) problems.push(`search ${w}: ${c.problem}`);
    hitLists.push(list(at(c.envelope?.data, 'hits')));
  }
  const picked: Picked[] = [];
  for (const handle of candidatesFrom(hitLists, n * 2)) {
    const c = await ulsp(ctx, 'symbol', [handle, '--limit', '1']);
    callMs.push(c.timed.ms);
    if (c.problem) problems.push(`symbol ${handle}: ${c.problem}`);
    const s = list(at(c.envelope?.data, 'symbols'))[0];
    if (!s) continue;
    picked.push({
      handle,
      name: String(s.name),
      path: String(s.path),
      kind: String(s.kind),
      line: num(s.line) ?? 0,
      pagerank: num(s.pagerank) ?? 0,
      incoming: num(s.incoming) ?? 0,
      outgoing: num(s.outgoing) ?? 0,
    });
  }
  return { words, picked: pickTop(picked, n), callMs, problems };
}
