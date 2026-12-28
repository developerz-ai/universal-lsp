/**
 * `bin/qa affected [set...] [--methods N] [--list] [--record]`: of the test files that run a
 * function, how many does each list name when that function changes, and how long is the list?
 *
 * The truth is evals/ran (sets.ts). Each function is asked about by a diff of the line it is
 * defined on, as CI would ask. A test file the recording never saw is neither right nor wrong.
 */
import { readFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { join } from 'node:path';

import { ok, step } from '../../lib/log.ts';
import { resolveTarget } from '../corpus.ts';
import { loadManifest } from '../corpus-manifest.ts';
import { pool } from '../evals/tasks-run.ts';
import { intFlag, parseArgs } from '../lib/args.ts';
import { reportDir, Scratch, ulspBin, writeReport } from '../lib/paths.ts';
import { timed } from '../lib/proc.ts';
import { QaError } from '../lib/stats.ts';
import { markdownTable } from '../lib/table.ts';
import { argvFor, type Ctx, classify, list, parseEnvelope, ulsp } from '../lib/ulsp.ts';
import { snapshotTree } from '../lib/workspace.ts';
import { recordSets, spread } from './record.ts';
import { loadRanSets, type RanMethod, type RanSet } from './sets.ts';

const TIMEOUT_MS = 10 * 60_000;

/** The lists that are held to the truth. */
export const LISTS = ['affected', 'affected --sure', 'impact', 'impact + possible'] as const;
export type ListName = (typeof LISTS)[number];

export interface Answer {
  at: string;
  name: string;
  truth: string[];
  given: Record<ListName, string[]>;
}

export interface Score {
  list: ListName;
  functions: number;
  /** Functions with a test file that runs them and is not listed. */
  short: number;
  recall: number;
  precision: number;
  /** Test files a list names, on average, of the recorded ones. */
  length: number;
}

/** A diff that changes line `line` of `path`, which reads `text`. */
export function diffOf(path: string, line: number, text: string): string {
  return `--- a/${path}\n+++ b/${path}\n@@ -${line},1 +${line},1 @@\n-${text} \n+${text}\n`;
}

export function scoreList(answers: Answer[], name: ListName): Score {
  const sum = (of: (a: Answer) => number) => answers.reduce((n, a) => n + of(a), 0);
  const hits = (a: Answer) => a.truth.filter((t) => a.given[name].includes(t)).length;
  const right = sum(hits);
  const given = sum((a) => a.given[name].length);
  return {
    list: name,
    functions: answers.length,
    short: answers.filter((a) => hits(a) < a.truth.length).length,
    recall: right / sum((a) => a.truth.length),
    precision: given ? right / given : 1,
    length: given / answers.length,
  };
}

async function askAbout(ctx: Ctx, set: RanSet, m: RanMethod): Promise<Answer> {
  const cut = m.at.lastIndexOf(':');
  const [path, line] = [m.at.slice(0, cut), Number(m.at.slice(cut + 1))];
  const text = readFileSync(join(ctx.root, path), 'utf8').split('\n')[line - 1] ?? '';
  const ask = async (verb: string, args: string[] = []) => {
    const t = await timed(argvFor(ctx, verb, ['--diff', '-', ...args]), {
      env: { XDG_CACHE_HOME: ctx.cacheHome },
      scratch: ctx.scratch,
      stdin: diffOf(path, line, text),
      timeoutMs: ctx.timeoutMs,
    });
    const envelope = parseEnvelope(t.stdout);
    const problem = classify(t, envelope, ['ok', 'false']);
    if (problem) throw new QaError(`${verb} ${m.at}: ${problem}`);
    return envelope?.data ?? {};
  };
  const recorded = new Set(set.files);
  const known = (paths: unknown) => (paths as string[]).filter((p) => recorded.has(p));
  const affected = await ask('affected');
  const impact = await ask('impact');
  const proven = known(impact['tests']);
  const possible = known(list(impact['possible_tests']).map((t) => t['path']));
  return {
    at: m.at,
    name: m.name,
    truth: m.ran.map((i) => set.files[i] as string),
    given: {
      affected: known(affected['paths']),
      'affected --sure': known(affected['sure']),
      impact: proven,
      'impact + possible': [...new Set([...proven, ...possible])],
    },
  };
}

const percent = (n: number) => `${(100 * n).toFixed(1)}%`;

export function table(rows: { set: RanSet; scores: Score[] }[]): string {
  return markdownTable(
    ['set', 'list', 'functions', 'with a test missing', 'recall', 'precision', 'files listed'],
    rows.flatMap(({ set, scores }) =>
      scores.map((s) => [
        ...[set.name, s.list, s.functions, s.short, percent(s.recall), percent(s.precision)],
        `${s.length.toFixed(1)} of ${set.files.length}`,
      ]),
    ),
  );
}

export async function affectedMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--methods'], ['--list', '--record']);
  if (p.switches.has('--record')) return recordSets(p.positional);
  const most = intFlag(p, '--methods', Number.MAX_SAFE_INTEGER);
  const sets = await loadRanSets(p.positional, (await loadManifest()).repos);
  const rows: { set: RanSet; scores: Score[]; answers: Answer[] }[] = [];
  for (const set of sets) {
    using scratch = new Scratch(`affected-${set.name}`);
    const target = await resolveTarget(set.repo.split('@')[0] as string);
    const copy = await snapshotTree(target.root, join(scratch.dir, 'copy'), target.subdir);
    const ctx: Ctx = {
      bin: ulspBin(),
      root: copy.root,
      cacheHome: scratch.cacheHome,
      scratch: scratch.dir,
      timeoutMs: TIMEOUT_MS,
    };
    step(`${set.name}: indexing`);
    const init = await ulsp(ctx, 'init');
    if (init.problem) throw new QaError(`${set.name}: init: ${init.problem}`);
    const methods = spread(set.methods, most);
    step(`${set.name}: ${methods.length} functions`);
    const answers: Answer[] = [];
    await pool(methods, Math.max(1, cpus().length / 2), async (m) => {
      answers.push(await askAbout(ctx, set, m));
    });
    answers.sort((a, b) => (a.at < b.at ? -1 : 1));
    rows.push({ set, answers, scores: LISTS.map((l) => scoreList(answers, l)) });
    if (p.switches.has('--list'))
      for (const a of answers) {
        const missed = a.truth.filter((t) => !a.given.affected.includes(t));
        if (missed.length) console.log(`  ${a.at} ${a.name}: affected misses ${missed.join(' ')}`);
      }
  }
  console.log(`\n${table(rows)}\n`);
  const path = join(reportDir(new Date()), 'affected.json');
  writeReport(
    path,
    rows.map(({ set, scores, answers }) => ({ set: set.name, scores, answers })),
  );
  ok(`every answer: ${path}`);
  return 0;
}
