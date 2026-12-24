/**
 * `bun scripts/qa/scip-sample.ts <report.json> <seed> <n> [--macro-text]`: draws `n` of the
 * certain edges SCIP never mentions from the report of a `bin/qa scip` run, for a reader to
 * judge; with --macro-text only those in the text of a #define. The samples read so far and
 * what they found: docs/engine/scip-samples.md.
 */
import { intFlag, parseArgs } from './lib/args.ts';
import { fnv1a, QaError } from './lib/stats.ts';
import type { ScipReport } from './scip.ts';
import type { Unconfirmed } from './scip-edges.ts';

/**
 * `n` of the unconfirmed edges for a reader to judge, the same ones for the same seed: in
 * the order of a hash of seed and edge, so an edge that comes or goes moves no other.
 */
export function sampled(
  edges: readonly Unconfirmed[],
  seed: string,
  n: number,
): { of: number; edges: Unconfirmed[] } {
  const key = (e: Unconfirmed) => fnv1a(seed + e.id);
  const order = [...edges].sort((a, b) => key(a) - key(b) || (a.id < b.id ? -1 : 1));
  return { of: order.length, edges: order.slice(0, n) };
}

if (import.meta.main) {
  const p = parseArgs(process.argv.slice(2), [], ['--macro-text']);
  const [report, seed, n] = p.positional;
  if (!report || !seed || !n)
    throw new QaError(
      'usage: bun scripts/qa/scip-sample.ts <report.json> <seed> <n> [--macro-text]',
    );
  const { wrongEdges } = (await Bun.file(report).json()) as ScipReport;
  const silent = wrongEdges.filter(
    (w) => w.silent && (w.macroText || !p.switches.has('--macro-text')),
  );
  const { of, edges } = sampled(silent, seed, intFlag({ ...p, values: { n } }, 'n', 1));
  console.log(`${edges.length} of ${of} certain edges SCIP never mentions, seed ${seed}:`);
  for (const [i, e] of edges.entries())
    console.log([`${i + 1}. ${e.id}`, ...e.text.map((t) => `     ${t}`)].join('\n'));
}
