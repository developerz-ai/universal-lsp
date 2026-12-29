/**
 * `bin/qa callers <directory> --as typescript|python [--functions N] [--seed S]`: who calls this
 * function, asked of ulsp and of CodeGraph, and judged by neither: the project's SCIP index, made by
 * scip-typescript (the TypeScript compiler) or scip-python (Pyright), says where each one is used.
 *
 * The questions are drawn from that index, not chosen: N functions and methods that another file
 * calls, and N that no other file uses, by a hash of their symbol and the seed. Both tools get
 * the name and the file that defines it, so the name is one that this file defines once.
 *
 * An answer is a set of files, without the defining one: the two name what is in a file
 * differently, but not the file. One is `found` when it is named and the index has a call there,
 * and `wrong` when the index has no use of the function there at all, nor of one that it overrides
 * or that overrides it. A file that only imports or passes it on is neither.
 *
 * Of the packages in one repository each is linked where the others look for it, as its package
 * manager would do; nothing is installed, and none of the project's code runs. A file that the index
 * did not read is judged in no answer.
 *
 * What the index does not know, such as a call through `any` or an untyped Python argument, is no
 * question here, and a tool that finds such a call is told that it is wrong. DEV-TIME ONLY.
 */
import { existsSync, mkdirSync, symlinkSync } from 'node:fs';
import { basename, dirname, join } from 'node:path';

import { has, run } from '../lib/cmd.ts';
import { ok, step } from '../lib/log.ts';
import { fromCodegraph, fromUlsp, parseCodegraph } from './compare.ts';
import { resolveTarget } from './corpus.ts';
import { loadManifest } from './corpus-manifest.ts';
import { intFlag, parseArgs } from './lib/args.ts';
import { trackAll } from './lib/checkout.ts';
import { reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { timed } from './lib/proc.ts';
import { fnv1a, QaError } from './lib/stats.ts';
import { markdownTable } from './lib/table.ts';
import { lineStarts, tsNames } from './lib/ts-names.ts';
import { at, list, ulsp } from './lib/ulsp.ts';
import { copyFiles, snapshotTree } from './lib/workspace.ts';
import type { ScipIndex } from './scip-decode.ts';
import { runIndexer, scopedSources } from './scip-indexer.ts';
import { symbolKind } from './scip-score.ts';

const DEFINITION = 0x1;
const TIMEOUT_MS = 30 * 60_000;
/** Entries of an answer: more than any function has callers, so that neither tool cuts its list. */
const MOST = '100000';

/** The manifest row whose pinned indexer reads the language, and what it is told here. */
const INDEXERS = {
  typescript: { row: 'hono', languages: ['typescript', 'tsx'], commands: undefined },
  python: {
    row: 'fastapi',
    languages: ['python'],
    commands: [
      ['env', 'PYTHONSAFEPATH=1', '{tools}/scip-python', 'index'].concat([
        ...['--project-name', 'project', '--project-version', '0', '--output', '{out}'],
      ]),
    ],
  },
} as const;

export interface Question {
  name: string;
  path: string;
  symbol: string;
  /** The other files with a call, and those with any use, of it or of what it is tied to. */
  calls: Set<string>;
  uses: Set<string>;
}

/** `node_modules/<name>` for each package of the repository at `root` that has a name. */
export async function linkPackages(root: string, files: readonly string[]): Promise<void> {
  for (const file of files.filter((path) => path.endsWith('/package.json'))) {
    const { name } = (await Bun.file(join(root, file)).json()) as { name?: unknown };
    if (typeof name !== 'string' || !/^(?:@[\w.-]+\/)?[\w-][\w.-]*$/.test(name)) continue;
    const link = join(root, 'node_modules', name);
    if (existsSync(link)) continue;
    mkdirSync(dirname(link), { recursive: true });
    symlinkSync(join(root, dirname(file)), link, 'dir');
  }
}

/** What brackets in Python may follow that are no call of it. */
const NO_CALLEE =
  /(?<![\w.])(?:and|assert|await|case|elif|else|except|from|if|in|is|not|or|raise|return|while|with|yield)$/;

/**
 * Whether Python calls the name between `before` and `after` on its line: `run()`, and `(run)()` or
 * `(lib.run)()`. In `it(run)()` the brackets are a call themselves, and it is what they return.
 */
function calledInPython(before: string, after: string): boolean {
  let right = after.trimStart();
  if (!right.startsWith(')')) return right.startsWith('(');
  let left = before.replace(/(?:\w+\s*\.\s*)+$/, '').trimEnd();
  while (left.endsWith('(') && right.startsWith(')')) {
    left = left.slice(0, -1).trimEnd();
    right = right.slice(1).trimStart();
  }
  return right.startsWith('(') && (!/[\p{L}\p{N}_)\]}"']$/u.test(left) || NO_CALLEE.test(left));
}

/** Every function and method that the index defines once, under a name its file defines once. */
export function questions(idx: ScipIndex, source: ReadonlyMap<string, string>): Question[] {
  const defined = new Map<string, { name: string; path: string; holds: boolean }[]>();
  const calls = new Map<string, Set<string>>();
  const uses = new Map<string, Set<string>>();
  const add = (to: Map<string, Set<string>>, symbol: string, path: string) =>
    to.set(symbol, (to.get(symbol) ?? new Set()).add(path));
  for (const { path, occurrences } of idx.documents) {
    const all = source.get(path) ?? '';
    const lines = all.split('\n');
    const starts = lineStarts(all);
    const names = path.endsWith('.py') ? undefined : tsNames(path, all);
    for (const { line, character, end, symbol, roles } of occurrences) {
      const text = lines[line];
      if (text === undefined || end === null || symbol.startsWith('local ')) continue;
      const ends = (starts[line] as number) + end;
      if (roles & DEFINITION) {
        const holds = names?.functions.has(ends) ?? false;
        const at = { name: text.slice(character, end), path, holds };
        defined.set(symbol, [...(defined.get(symbol) ?? []), at]);
      } else {
        add(uses, symbol, path);
        const called = names
          ? names.called.has(ends)
          : calledInPython(text.slice(0, character), text.slice(end));
        if (called) add(calls, symbol, path);
      }
    }
  }
  const tied = new Map<string, Set<string>>();
  for (const [symbol, others] of idx.implementations ?? [])
    for (const other of others) {
      add(tied, symbol, other);
      add(tied, other, symbol);
    }
  const names = new Map<string, number>();
  for (const { name, path } of [...defined.values()].flat())
    names.set(`${path}#${name}`, (names.get(`${path}#${name}`) ?? 0) + 1);

  const out: Question[] = [];
  for (const [symbol, sites] of defined) {
    const [site] = sites;
    if (site === undefined || sites.length !== 1 || names.get(`${site.path}#${site.name}`) !== 1)
      continue;
    const kind = symbolKind(symbol);
    if (kind !== 'function' && !(kind === 'term' && site.holds)) continue;
    if (!/^[A-Za-z_]\w*$/.test(site.name) || /^(?:constructor|__\w+__)$/.test(site.name)) continue;
    const elsewhere = (paths?: Set<string>) =>
      new Set([...(paths ?? [])].filter((path) => path !== site.path));
    const all = [symbol, ...(tied.get(symbol) ?? [])].flatMap((s) => [...(uses.get(s) ?? [])]);
    out.push({
      name: site.name,
      path: site.path,
      symbol,
      calls: elsewhere(calls.get(symbol)),
      uses: elsewhere(new Set(all)),
    });
  }
  return out;
}

/** `n` of those that another file calls, and `n` that no other file uses. */
export function draw(all: readonly Question[], n: number, seed: number): Question[] {
  const order = (q: Question) => fnv1a(`${seed} ${q.symbol}`);
  const some = (of: Question[]) => of.sort((a, b) => order(a) - order(b)).slice(0, n);
  return [
    ...some(all.filter((q) => q.calls.size > 0)),
    ...some(all.filter((q) => q.uses.size === 0)),
  ];
}

export interface Tally {
  /** Files with a call, over the questions, and those of them that were named. */
  calls: number;
  found: number;
  /** Files named, and those of them without any use. */
  named: number;
  wrong: number;
  /** Questions answered with every file that calls, and with none that does not use it. */
  exact: number;
  /** No answer: the tool does not know the function. */
  unknown: number;
}

export function tally(
  asked: readonly { q: Question; files: Set<string> | null }[],
  judged: ReadonlySet<string>,
): Tally {
  const out: Tally = { calls: 0, found: 0, named: 0, wrong: 0, exact: 0, unknown: 0 };
  for (const { q, files } of asked) {
    const named = [...(files ?? [])].filter((path) => path !== q.path && judged.has(path));
    const found = named.filter((path) => q.calls.has(path)).length;
    const wrong = named.filter((path) => !q.uses.has(path)).length;
    out.calls += q.calls.size;
    out.found += found;
    out.named += named.length;
    out.wrong += wrong;
    out.exact += files !== null && found === q.calls.size && wrong === 0 ? 1 : 0;
    out.unknown += files === null ? 1 : 0;
  }
  return out;
}

/** The files of ulsp's answer. What overrides the function is in it as well, and is no caller. */
export function callersOf(data: unknown): Set<string> {
  const incoming = list(at(data, 'incoming')).filter(({ edge }) => !/^overrides/.test(`${edge}`));
  return fromUlsp('callers', { incoming }).files;
}

const share = (part: number, of: number) => (of === 0 ? '-' : `${((part / of) * 100).toFixed(1)}%`);

export type As = keyof typeof INDEXERS;

/**
 * The project in `directory` in copies under `dir`, one for each of `arms` and one that the
 * language's own tool has read: its index, and the text of the files in that.
 */
export async function indexed(directory: string, as: As, dir: string, arms: readonly string[]) {
  const spec = INDEXERS[as];
  if (!spec) throw new QaError(`--as: one of ${Object.keys(INDEXERS).join(', ')}`);
  const row = (await loadManifest()).repos.find((r) => r.name === spec.row);
  if (!row?.scip) throw new QaError(`${spec.row} has no indexer in the manifest`);
  const target = await resolveTarget(directory);
  const name = basename(target.root);
  const judge = join(dir, 'judge');
  const { root, files } = await snapshotTree(target.root, judge);
  for (const arm of arms) copyFiles(root, files, join(dir, arm));
  for (const each of [root, ...arms.map((arm) => join(dir, arm))]) await trackAll(each);

  await linkPackages(judge, files);
  const { scope: _, ...pinned } = row.scip;
  const commands = spec.commands?.map((c) => [...c]) ?? pinned.commands;
  step(`${name}: ${pinned.indexer}`);
  const sources = scopedSources(files, undefined, spec.languages);
  const { index } = await runIndexer({ ...pinned, commands }, judge, sources, dir);
  const text = new Map<string, string>();
  for (const { path } of index.documents) text.set(path, await Bun.file(join(judge, path)).text());
  return { name, root: dir, index, text, indexer: pinned.indexer };
}

export async function callersMain(argv: string[]): Promise<number> {
  const p = parseArgs(argv, ['--as', '--functions', '--seed']);
  const n = intFlag(p, '--functions', 200);
  const seed = intFlag(p, '--seed', 1);
  const [directory] = p.positional;
  if (!directory)
    throw new QaError('usage: bin/qa callers <directory> --as typescript|python [--functions N]');
  if (!(await has('codegraph'))) throw new QaError('codegraph is not installed');
  using scratch = new Scratch('callers');
  const arms = ['ulsp', 'codegraph'] as const;
  const { name, index, text, indexer } = await indexed(
    directory,
    p.values['--as'] as As,
    scratch.dir,
    arms,
  );
  const [root, theirs] = arms.map((arm) => join(scratch.dir, arm)) as [string, string];
  const judged = new Set(text.keys());
  const all = questions(index, text);
  const asked = draw(all, n, seed);
  step(`${name}: ${index.documents.length} files, ${all.length} functions, ${asked.length} drawn`);

  const base = { scratch: scratch.dir, timeoutMs: TIMEOUT_MS };
  const ctx = { ...base, bin: ulspBin(), root, cacheHome: scratch.cacheHome };
  const init = await ulsp(ctx, 'init', ['--no-marker']);
  if (init.problem) throw new QaError(`ulsp init: ${init.problem}`);
  const env = { ...process.env, CODEGRAPH_TELEMETRY: '0', CODEGRAPH_NO_UPDATE_CHECK: '1' };
  const cg = (args: string[]) => timed(['codegraph', ...args], { ...base, cwd: theirs, env });
  const made = await cg(['init', '-y', theirs]);
  if (made.code !== 0) throw new QaError(`codegraph init: ${made.stderr.trim()}`);

  const answers = { ulsp: [], all: [], codegraph: [] } as Record<
    'ulsp' | 'all' | 'codegraph',
    { q: Question; files: Set<string> | null }[]
  >;
  for (const q of asked) {
    for (const [arm, flags] of [
      ['ulsp', []],
      ['all', ['--allow-heuristic']],
    ] as const) {
      const said = await ulsp(ctx, 'relations', [`${q.path}:${q.name}`, '--limit', MOST, ...flags]);
      const known = said.envelope?.status === 'ok';
      answers[arm].push({ q, files: known ? callersOf(said.envelope?.data) : null });
    }
    const said = await cg(['callers', q.name, '-f', q.path, '-l', MOST, '--json', '-p', theirs]);
    const json = parseCodegraph(said.stdout) as { targets?: unknown[] } | null;
    const known = said.code === 0 && json !== null;
    answers.codegraph.push({ q, files: known ? fromCodegraph('callers', json).files : null });
  }

  const versions = {
    ulsp: (await run([ctx.bin, '--version'])).stdout.trim(),
    codegraph: (await run(['codegraph', '--version'])).stdout.trim(),
  };
  const rows = [
    [`ulsp ${versions.ulsp}`, tally(answers.ulsp, judged)],
    ['with what it only guesses', tally(answers.all, judged)],
    [`CodeGraph ${versions.codegraph}`, tally(answers.codegraph, judged)],
  ] as const;
  const wanted = asked.length;
  console.log(
    `\n**${name}**: ${wanted} questions, seed ${seed}\n\n` +
      markdownTable(
        ['', 'calling files found', 'named files that are wrong', 'answers all right', 'unknown'],
        rows.map(([who, t]) => [
          who,
          `${t.found} of ${t.calls} (${share(t.found, t.calls)})`,
          `${t.wrong} of ${t.named} (${share(t.wrong, t.named)})`,
          `${t.exact} of ${wanted} (${share(t.exact, wanted)})`,
          t.unknown,
        ]),
      ),
  );
  const listed = (files: Set<string> | null) => (files === null ? null : [...files].sort());
  const out = join(reportDir(new Date()), `callers-${name}.json`);
  writeReport(out, {
    versions,
    indexer,
    seed,
    tallies: Object.fromEntries(rows),
    questions: asked.map((q, i) => ({
      name: q.name,
      path: q.path,
      calls: listed(q.calls),
      uses: listed(q.uses),
      ulsp: listed(answers.ulsp[i]?.files ?? null),
      all: listed(answers.all[i]?.files ?? null),
      codegraph: listed(answers.codegraph[i]?.files ?? null),
    })),
  });
  ok(`each question with its answers: ${out}`);
  return 0;
}
