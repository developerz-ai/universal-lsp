/**
 * `bin/qa scip <repo> [--refs N] [--explain] [--allow-project-build]` — accuracy
 * against a SCIP index produced offline by the language's compiler-grade indexer
 * (plan 101 slice 22 §Ground truth, slice 10's accuracy harness).
 *
 *   ground truth  SCIP global symbols defined in the repo (locals and externals
 *                 dropped), and every non-definition occurrence of them
 *   definitions   ulsp's `textDocument/documentSymbol` name starts vs SCIP's, by
 *                 site (path, line, column): one per symbol, even on a shared line
 *   certain edges the graph edges ulsp calls certain that SCIP confirms, raw and
 *                 adjusted (scip-edges.ts has the rules): the >= 0.95 target. C++ is
 *                 held to >= 0.99 of those SCIP has an opinion on
 *   uses          SCIP's references, by whether a certain edge covers them (scip-uses.ts);
 *                 printed, not gated
 *   references    ulsp's `textDocument/definition` at each reference's start lands
 *                 on a SCIP definition site of that symbol, or of another one the index
 *                 has at that place (path, line, column)
 *
 * DEV-TIME ONLY: the indexer is pinned on the manifest row (`scip`,
 * scip-indexer.ts), never a build or runtime dependency. One that executes the
 * corpus's own build (`runsProjectBuild`) needs --allow-project-build, which only
 * .github/workflows/rust-truth.yml passes. The numbers are gated against tests/corpus/scip/baseline.json;
 * every run prints the entry to record there, and a repo with none fails.
 */
import { realpathSync } from 'node:fs';
import { join } from 'node:path';

import { ok, step, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { loadManifest } from './corpus-manifest.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { REPO_ROOT, reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { timed } from './lib/proc.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { ulsp } from './lib/ulsp.ts';
import { snapshotTree } from './lib/workspace.ts';
import { ask } from './lsp/ask.ts';
import { type Encoding, inside, type ScipIndex } from './scip-decode.ts';
import {
  ADJUSTMENTS,
  type EdgeScores,
  ranked,
  scoreEdges,
  type Unconfirmed,
  type WrongEdge,
} from './scip-edges.ts';
import { explain } from './scip-explain.ts';
import { runIndexer, scopedSources } from './scip-indexer.ts';
import {
  BASELINE,
  type Baseline,
  baselineEntry,
  CERTAIN_TARGET,
  type Coverage,
  gate,
  groundTruth,
  improvements,
  kindRows,
  missedRefs,
  noOpinion,
  OPINION_FLOOR,
  type Scores,
  sampleRefs,
  score,
} from './scip-score.ts';
import { parseGraph, ScipText } from './scip-text.ts';
import { scoreUses, type UseScore, useRows } from './scip-uses.ts';

/**
 * The index held against the pinned sources: `omitted` were never indexed, `extra`
 * lie outside the scope (and are dropped from the truth). Both are part of what a
 * baseline records, so the truth set cannot shrink or grow unseen.
 */
export function documentCoverage(
  idx: ScipIndex,
  root: string,
  sources: readonly string[],
): { index: ScipIndex; coverage: Coverage } {
  if (sources.length === 0) throw new QaError('No source documents match the pinned SCIP scope');
  const base = realpathSync(root);
  const wanted = new Set(sources);
  const seen = new Set<string>();
  for (const { path } of idx.documents) {
    if (seen.has(path)) throw new QaError(`Duplicate SCIP document ${path}`);
    seen.add(path);
    inside(base, realpathSync(join(base, path)));
  }
  return {
    index: { ...idx, documents: idx.documents.filter((d) => wanted.has(d.path)) },
    coverage: {
      omitted: sources.filter((path) => !seen.has(path)).sort(),
      extra: [...seen].filter((path) => !wanted.has(path)).sort(),
    },
  };
}

/** The graph of the tree ulsp just answered for, from its own export. */
async function exportGraph(root: string, scratch: Scratch) {
  const ctx = {
    bin: ulspBin(),
    root,
    cacheHome: scratch.cacheHome,
    scratch: scratch.dir,
    timeoutMs: 10 * 60_000,
  };
  const init = await ulsp(ctx, 'init', ['--no-marker']);
  if (init.problem) throw new QaError(`ulsp init: ${init.problem}`);
  const out = join(scratch.dir, 'graph.jsonl');
  const t = await timed([ctx.bin, 'export', '--jsonl', out, '--root', root], {
    env: { XDG_CACHE_HOME: ctx.cacheHome },
    scratch: scratch.dir,
    timeoutMs: ctx.timeoutMs,
  });
  if (t.code !== 0) throw new QaError(`ulsp export failed (exit ${t.code}): ${t.stderr.trim()}`);
  return parseGraph(await Bun.file(out).text());
}

/** The certain-edge lines: raw, adjusted, and what every rule moved. */
function edgeLines(e: EdgeScores, unanswered: readonly WrongEdge[]): string {
  const { raw, adjusted, outsideMacros, opinion, adjustments } = e.certain;
  const { unseen, macroBody, macroConfirmed, silent, noAnswer, unjudged, literalKeys } = e.certain;
  const pct = (v: number) => `${(v * 100).toFixed(1)}%`;
  const rules = Object.entries(adjustments).map(
    ([k, n]) => `  ${n} ${k}: ${ADJUSTMENTS[k as keyof typeof ADJUSTMENTS].rule}`,
  );
  return [
    '',
    'Certain-edge precision:',
    '',
    markdownTable(
      ['edges', 'judged', 'right', 'precision'],
      [
        ['certain, raw', raw.judged, raw.right, pct(raw.precision)],
        ['certain, adjusted', adjusted.judged, adjusted.right, pct(adjusted.precision)],
        [
          'certain, raw outside #define bodies',
          outsideMacros.judged,
          outsideMacros.right,
          pct(outsideMacros.precision),
        ],
        ...(opinion
          ? [
              [
                'certain, that SCIP has an opinion on',
                opinion.judged,
                opinion.right,
                pct(opinion.precision),
              ],
            ]
          : []),
        ['candidate, raw', e.candidate.judged, e.candidate.right, pct(e.candidate.precision)],
        ['candidate, the only one', e.alone.judged, e.alone.right, pct(e.alone.precision)],
      ],
    ),
    '',
    `Not judged in adjusted, every use is in an #if branch SCIP never saw (C++): ${unseen}`,
    `Left out outside #define bodies, every use is in the text of one, where SCIP records mostly nothing if that macro is never used (C, C++): ${macroBody + macroConfirmed}, of which it confirms ${macroConfirmed}`,
    'Adjustments (edges moved from wrong to right):',
    ...rules,
    `Still counted wrong, though SCIP never mentions the name there: ${silent}`,
    `  of these, SCIP gave no answer: ${noAnswer} (the name is in the source, and SCIP recorded something else on that line)`,
    ...ranked(unanswered, 2).map(
      (r) => `    ${r.count} to ${r.cause}, such as ${r.examples.join(', ')}`,
    ),
    `Not judged, SCIP defines nothing at the target: ${unjudged}`,
    `Not judged, the key of an object literal, which SCIP ties to no member (TypeScript): ${literalKeys}`,
    `Target ${pct(CERTAIN_TARGET)} (adjusted): ${adjusted.precision >= CERTAIN_TARGET ? 'met' : 'missed'}`,
    ...(opinion
      ? [
          `Floor ${pct(OPINION_FLOOR)} (that SCIP has an opinion on): ${opinion.precision >= OPINION_FLOOR ? 'met' : 'missed'}`,
          `Not judged there, SCIP never mentions the name or never saw the branch: ${raw.judged - opinion.judged} of ${raw.judged} (${pct(noOpinion(e.certain) as number)})`,
        ]
      : []),
  ].join('\n');
}

export interface ScipReport {
  repo: string;
  indexer: string;
  encoding: Encoding;
  documents: number;
  /** References of the index that are no question (scip-score.ts). */
  leftOut: number;
  coverage: Coverage;
  indexMs: number;
  askMs: number;
  scores: Scores;
  edges: EdgeScores;
  uses: UseScore[];
  wrongEdges: Unconfirmed[];
  noAnswerEdges: WrongEdge[];
  gate: string[];
  missedRefs: Array<{ at: string; want: string; got: string[] }>;
}

export async function scipMain(argv: string[]): Promise<number> {
  const p = parseArgs(argv, ['--refs'], ['--allow-project-build', '--explain']);
  const n = intFlag(p, '--refs', 2000);
  const name = p.positional[0];
  if (!name || p.positional.length !== 1)
    throw new QaError('usage: bin/qa scip <repo> [--refs N] [--explain] [--allow-project-build]');
  const row = (await loadManifest()).repos.find((r) => r.name === name);
  if (!row?.scip) throw new QaError(`${name}: no \`scip\` indexer pinned on its manifest row`);
  if (row.scip.runsProjectBuild && !p.switches.has('--allow-project-build'))
    throw new QaError(
      `${name}: ${row.scip.indexer} executes the build scripts and macros of the project and its ` +
        'dependencies, so it runs on a disposable machine only: rust-truth.yml does, at each ' +
        'engine tag. On a container or VM you will throw away: --allow-project-build',
    );
  ulspBin(); // a missing binary fails here, not after minutes of indexing
  const target = await resolveTarget(name);
  using scratch = new Scratch(`scip-${name}`);
  const tree = await snapshotTree(target.root, join(scratch.dir, 'repo'), target.subdir);

  step(`${name}: ${row.scip.indexer}`);
  const sources = scopedSources(tree.files, row.scip.scope, row.languages);
  const indexed = await runIndexer(row.scip, tree.root, sources, scratch.dir);
  const { index: idx, coverage } = documentCoverage(indexed.index, tree.root, sources);
  const truth = groundTruth(idx);
  const refs = sampleRefs(truth.references, n);
  step(`${name}: ${idx.documents.length} documents, asking ulsp about ${refs.length} references`);
  const started = performance.now();
  const answers = await ask(tree.root, scratch.cacheHome, idx, refs, row.scip.encoding);
  const askMs = performance.now() - started;
  const source = new Map<string, string>();
  for (const { path } of idx.documents)
    source.set(path, await Bun.file(join(tree.root, path)).text());
  const scip = new ScipText(idx, answers.encoding, source);
  const all = answers.definitions.length;
  const named = answers.definitions.filter((place) => !scip.isTitle(place));
  const scores = score(truth, { ...answers, definitions: named }, scip);
  const graph = await exportGraph(tree.root, scratch);
  const edges = scoreEdges(graph, scip);
  const uses = scoreUses(graph, scip);

  const baselines = (await Bun.file(join(REPO_ROOT, BASELINE)).json()) as Record<
    string,
    Baseline | null
  >;
  const base = baselines[name];
  const report: ScipReport = {
    repo: name,
    indexer: row.scip.indexer,
    encoding: answers.encoding,
    documents: idx.documents.length,
    leftOut: truth.leftOut,
    coverage,
    indexMs: indexed.ms,
    askMs,
    scores,
    edges: edges.scores,
    uses,
    wrongEdges: edges.wrong,
    noAnswerEdges: edges.noAnswer,
    gate: gate(scores, edges.scores, coverage, base ?? null),
    missedRefs: missedRefs(answers),
  };
  const out = join(reportDir(new Date()), `scip-${name}.json`);
  writeReport(out, report);
  const pct = (v: number) => `${(v * 100).toFixed(1)}%`;
  console.log(
    `\n**scip — ${name}** (${row.scip.indexer}, ${answers.encoding}, ${idx.documents.length} documents)\n\n` +
      markdownTable(
        ['', 'truth', 'answered', 'matched', 'recall', 'precision'],
        (
          [
            ['definitions', scores.definitions],
            ['references', scores.references],
            ['references at their own name', scores.atName],
          ] as const
        ).flatMap(([k, m]) =>
          m ? [[k, m.truth, m.answered, m.matched, pct(m.recall), pct(m.precision)]] : [],
        ),
      ) +
      `\n\n${scores.byPlace} of the references are right by another symbol SCIP has at the place\n` +
      `${truth.leftOut} of all in the index are left out: SCIP has a definition there and none elsewhere` +
      `\n${all - named.length} definitions are left out: tests by their title, for which SCIP has no symbol` +
      '\n\nBy symbol kind (definition recall; reference recall / precision):\n\n' +
      markdownTable(
        ['kind', 'defs', 'def recall', 'refs', 'ref recall', 'ref precision'],
        kindRows(scores),
      ) +
      `\n${edgeLines(edges.scores, edges.noAnswer)}` +
      '\n\nUses that SCIP has, by the edge that covers them (not gated):\n\n' +
      markdownTable(['uses of a', 'uses', 'certain', 'candidate', 'no edge'], useRows(uses)),
  );
  if (p.switches.has('--explain')) console.log(explain(truth, answers, graph, edges));
  console.log(
    `\nMeasured entry for ${BASELINE}:\n"${name}": ${JSON.stringify(baselineEntry(scores, edges.scores, coverage), null, 2)}\n`,
  );
  for (const i of base ? improvements(scores, edges.scores, base) : []) warn(i);
  for (const g of report.gate) warn(g);
  if (report.gate.length) return 1;
  ok(`within one point of the baseline; report: ${out}`);
  return 0;
}
