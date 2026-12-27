/**
 * `bin/qa recall <repo...> [--names N]` — of the files that call a function, how many does ulsp
 * name? Asked for the N functions of a repository (50), and as many methods, that are defined exactly
 * once and called from the most files. The files that call one are found by a text search outside
 * comments and strings, with the rule of `bench/codegraph_bench.ts`, which asks one such question.
 *
 * It measures and gates nothing: a text search takes `x.close_all()` for a call of the project's own
 * `close_all` though `x` is a library's, so each file missed is read before it is called a miss.
 */
import { readFileSync } from 'node:fs';
import { extname, join } from 'node:path';

import { askable, filesOf, mostCalled, type Question } from '../../bench/codegraph_bench.ts';
import { readCode } from '../../bench/questions.ts';
import { ok, step } from '../lib/log.ts';
import { resolveTarget, type Target } from './corpus.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { type Ctx, list, ulsp } from './lib/ulsp.ts';
import { snapshotTree } from './lib/workspace.ts';

const TIMEOUT_MS = 30 * 60_000;
const NAMES = 50;
/** Languages the text search reads. Those of one row call each other's functions by name. */
const FAMILIES = [['.go'], ['.kt', '.java'], ['.swift'], ['.rs'], ['.py'], ['.ts', '.tsx']];

/** One function: the files that call it by the text search, held against those ulsp names. */
export interface Answer extends Question {
  /** Of `files`, those ulsp names, and those of them for a use it resolved. */
  found: string[];
  proven: string[];
  /** Of `files`, those ulsp lists without `--allow-heuristic`. */
  byDefault: string[];
  missed: string[];
  /** Named and no call: the name is used there in another way (an import, a value), or not at all. */
  otherUse: string[];
  noUse: string[];
}

/** The part of a repository the text search reads: the files of its most common language. */
export function mainSources(files: readonly string[]): string[] {
  const of = (family: string[]) => files.filter((f) => family.includes(extname(f)));
  const [most = []] = FAMILIES.map(of).sort((a, b) => b.length - a.length);
  if (!most.length) throw new QaError('no file in a language the text search reads');
  return most;
}

/** Holds the files ulsp names against the ones that call the function. */
export function judge(
  question: Question,
  all: ReturnType<typeof filesOf>,
  byDefault: string[],
  uses: (path: string) => boolean,
): Answer {
  const calls = new Set(question.files);
  const named = new Set(all.files);
  const others = all.files.filter((f) => !calls.has(f));
  return {
    ...question,
    found: question.files.filter((f) => named.has(f)),
    proven: (all.proven ?? []).filter((f) => calls.has(f)),
    byDefault: byDefault.filter((f) => calls.has(f)),
    missed: question.files.filter((f) => !named.has(f)),
    otherUse: others.filter(uses),
    noUse: others.filter((f) => !uses(f)),
  };
}

/** Of the symbols a name stands for, the handle of the one that is called, and defined in `home`. */
export function calledAt(home: string, symbols: Record<string, unknown>[]): string | undefined {
  const [one] = symbols.filter(
    ({ path, kind }) => path === home && ['function', 'method'].includes(String(kind)),
  );
  return one && String(one['handle']);
}

export interface RecallReport {
  repo: string;
  answers: Answer[];
}

const COUNTS = ['files', 'found', 'proven', 'byDefault', 'otherUse', 'noUse'] as const;

/** One row for each repository, free functions and methods apart: files counted once per function. */
export function recallTable(reports: RecallReport[]): string {
  const rows = reports.flatMap(({ repo, answers }) =>
    [true, false].map((free) => {
      const some = answers.filter((a) => a.free === free);
      const sum = (key: (typeof COUNTS)[number]) => some.reduce((n, a) => n + a[key].length, 0);
      return [repo, free ? 'functions' : 'methods', some.length, ...COUNTS.map(sum)];
    }),
  );
  return markdownTable(
    [
      ...['repo', 'asked about', 'names', 'files that call', 'found', 'proven', 'by default'],
      ...['another use', 'no use'],
    ],
    rows,
  );
}

/** The `names` free functions called from the most files, then as many methods. */
export function questions(sources: ReadonlyMap<string, string>, names: number): Question[] {
  const all = askable(sources).sort(mostCalled);
  return [true, false].flatMap((free) => all.filter((q) => q.free === free).slice(0, names));
}

/** Asks an indexed copy about its `questions`. */
export async function recall(
  repo: string,
  ctx: Ctx,
  files: readonly string[],
  names: number,
): Promise<RecallReport> {
  const read = (f: string) => readFileSync(join(ctx.root, f), 'utf8');
  const sources = new Map(mainSources(files).map((f) => [f, read(f)]));
  const relations = async (symbol: string, flags: string[]) => {
    const args = [symbol, '--limit', '100000', ...flags];
    const call = await ulsp(ctx, 'relations', args, ['ok', 'false', 'usage']);
    if (call.problem) throw new QaError(`${repo}: relations ${symbol}: ${call.problem}`);
    return call;
  };
  // A name may stand for more than the function, such as the module it is in: it is asked by handle.
  const ask = async ({ name, home }: Question, ...flags: string[]) => {
    let call = await relations(name, flags);
    if (call.envelope?.status !== 'ok') {
      const handle = calledAt(home, list(call.envelope?.data['candidates']));
      if (handle === undefined) return { files: [], proven: [] };
      call = await relations(handle, flags);
    }
    return filesOf('ulsp', call.timed.stdout);
  };
  const answers: Answer[] = [];
  for (const question of questions(sources, names)) {
    const word = new RegExp(`\\b${question.name}\\b`);
    const uses = (f: string) => word.test(sources.has(f) ? readCode(read(f), f).code : read(f));
    const all = await ask(question, '--allow-heuristic');
    answers.push(judge(question, all, (await ask(question)).files, uses));
  }
  return { repo, answers };
}

/** Asks a copy of `target`, indexed for it alone. */
export async function recallOf(target: Target, names: number): Promise<RecallReport> {
  using scratch = new Scratch(`recall-${target.name}`);
  const { root, files } = await snapshotTree(target.root, join(scratch.dir, 'src'), target.subdir);
  const ctx: Ctx = {
    ...{ bin: ulspBin(), root, cacheHome: scratch.cacheHome, scratch: scratch.dir },
    timeoutMs: TIMEOUT_MS,
  };
  step(`${target.name}: index, then ${names} functions`);
  const init = await ulsp(ctx, 'init');
  if (init.problem) throw new QaError(`${target.name}: init: ${init.problem}`);
  return await recall(target.name, ctx, files, names); // `using` removes the copy on return
}

export async function recallMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--names']);
  const names = intFlag(p, '--names', NAMES);
  const reports: RecallReport[] = [];
  for (const spec of p.positional) reports.push(await recallOf(await resolveTarget(spec), names));
  const out = join(reportDir(new Date()), 'recall.json');
  writeReport(out, reports);
  console.log(`\n${recallTable(reports)}\n`);
  for (const { repo, answers } of reports)
    for (const a of answers)
      if (a.missed.length + a.noUse.length)
        console.log(
          [
            `${repo} ${a.name}: ${a.found.length} of ${a.files.length}`,
            ...a.missed.map((f) => `  missed ${f}`),
            ...a.noUse.map((f) => `  no use ${f}`),
          ].join('\n'),
        );
  ok(`every answer is in ${out}`);
  return 0;
}
