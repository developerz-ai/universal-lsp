/**
 * `bin/qa affected --record [set...]`: where evals/ran comes from. In a scratch copy of a pinned
 * repository its own tests run once, and a recorder in the language of the project notes which of
 * its functions each test file runs.
 *
 * It runs the project's code and installs what its tests need: on a disposable machine
 * (`bin/dev remote`), never on a developer's.
 */
import { mkdirSync, readdirSync, readFileSync } from 'node:fs';
import { cpus } from 'node:os';
import { join } from 'node:path';

import { ok, step } from '../../lib/log.ts';
import { resolveTarget } from '../corpus.ts';
import { loadTaskSets, pool } from '../evals/tasks-run.ts';
import { Scratch } from '../lib/paths.ts';
import { timed } from '../lib/proc.ts';
import { QaError } from '../lib/stats.ts';
import { copyFiles, snapshotTree } from '../lib/workspace.ts';
import { type RanMethod, type RanSet, ranPath, writeRanSet } from './sets.ts';

const HERE = import.meta.dir;
const INSTALL_TIMEOUT_MS = 10 * 60_000;
const TESTS_TIMEOUT_MS = 60 * 60_000;

/** How the tests of a set run beside its recorder. What they need installed is evals/tasks's. */
interface Recorder {
  /** The files whose functions count. */
  sources: RegExp;
  /** Commands before the tests, in the copy. */
  before?: string[][];
  /** One command for each test file when it holds `{file}`, one for all otherwise. */
  run: string[];
  /** What the runner prints once it is through, failures or not. Without it the run says nothing. */
  through: RegExp;
  /** Functions kept, spread over all of them; every one when there are fewer. */
  most: number;
}

const RECORDERS: Record<string, Recorder> = {
  rack: {
    sources: /^lib\//,
    run: ['ruby', '-r', join(HERE, 'record.rb'), '-Ilib', '-Itest', '{file}'],
    through: /^\d+ runs, \d+ assertions/m,
    most: 500,
  },
  hono: {
    sources: /^src\//,
    before: [['node', join(HERE, 'instrument.mjs')]],
    run: ['node_modules/.bin/vitest', '--run', '--coverage.enabled=false'],
    through: /^\s*Test Files .*\(\d+\)/m,
    most: 500,
  },
  django: {
    sources: /^django\//,
    // A failure in a worker comes back with its traceback, which nothing else can send.
    before: [['python3', '-m', 'pip', 'install', '--quiet', 'tblib==3.0.0']],
    run: ['python3', join(HERE, 'record.py'), 'tests/runtests.py', `--parallel=${cpus().length}`],
    through: /^Ran \d+ tests in /m,
    most: 300,
  },
};

/** What a recorder writes: the functions a test file ran, `[path, line, name]` each. */
export interface Ran {
  test: string;
  ran: [string, number, string][];
}

/**
 * The functions of `sources` that ran and the test files that ran each, by place. Those of one line
 * are one, whatever they are called: `affected` is asked about a line that changed. `lineOf` finds the
 * line a function's name is on, from the one its recorder gave: Python gives the first decorator's.
 */
export function merge(
  all: Ran[],
  sources: RegExp,
  lineOf: (path: string, line: number, name: string) => number | undefined,
): { files: string[]; methods: RanMethod[] } {
  const files = [...new Set(all.map((r) => r.test))].sort();
  const at = new Map(files.map((f, i) => [f, i]));
  const methods = new Map<string, { method: RanMethod; by: Set<number> }>();
  for (const { test, ran } of all)
    for (const [path, first, name] of ran) {
      const line = sources.test(path) ? lineOf(path, first, name) : undefined;
      if (line === undefined) continue; // made at run time, by a string or a macro
      const place = `${path}:${line}`;
      const known = methods.get(place) ?? { method: { at: place, name, ran: [] }, by: new Set() };
      known.by.add(at.get(test) as number);
      methods.set(place, known);
    }
  const byPlace = (a: RanMethod, b: RanMethod) => (a.at < b.at ? -1 : 1);
  return {
    files,
    methods: [...methods.values()]
      .map(({ method, by }) => ({ ...method, ran: [...by].sort((a, b) => a - b) }))
      .sort(byPlace),
  };
}

/** Decorators are few: a name further down is another's. */
const MOST_ABOVE = 10;

/** The line `name` is on, for a definition that begins on `line`: Python counts from its first decorator. */
export function nameLine(lines: string[], line: number, name: string): number | undefined {
  const at = lines
    .slice(line - 1, line + MOST_ABOVE)
    .findIndex((l) => l.includes(name.replace(/=$/, '')));
  return at < 0 ? undefined : line + at;
}

/** `most` of `all`, spread evenly: the same ones each time, and of every part of the project. */
export function spread<T>(all: T[], most: number): T[] {
  if (all.length <= most) return all;
  return Array.from({ length: most }, (_, i) => all[Math.floor((i * all.length) / most)] as T);
}

async function record(name: string): Promise<RanSet> {
  const recorder = RECORDERS[name];
  const [set] = await loadTaskSets([name]);
  if (!recorder || !set)
    throw new QaError(`nothing records ${name} (known: ${Object.keys(RECORDERS).join(', ')})`);
  using scratch = new Scratch(`ran-${name}`);
  const target = await resolveTarget(set.repo.split('@')[0] as string);
  const pristine = await snapshotTree(target.root, join(scratch.dir, 'pristine'), target.subdir);
  const root = join(scratch.dir, 'copy');
  const log = join(scratch.dir, 'ran');
  copyFiles(pristine.root, pristine.files, root);
  mkdirSync(log);
  const env = {
    ...Object.fromEntries(
      Object.entries(set.tests.env ?? {}).map(([k, v]) => [
        k,
        v.replaceAll('{scratch}', scratch.dir),
      ]),
    ),
    NO_COLOR: '1', // `through` reads what the runner prints
    RAN_ROOT: root,
    RAN_LOG: log,
  };
  const opts = { cwd: root, env, scratch: scratch.dir };
  for (const argv of [...set.tests.prepare, ...(recorder.before ?? [])]) {
    step(`${name}: ${argv.join(' ')}`);
    const t = await timed(argv, { ...opts, timeoutMs: INSTALL_TIMEOUT_MS });
    if (t.code !== 0) throw new QaError(`\`${argv.join(' ')}\` failed: ${t.stderr.slice(-800)}`);
  }
  step(`${name}: its tests`);
  const each = recorder.run.includes('{file}');
  const files = each ? [...new Bun.Glob(set.tests.files).scanSync(root)].sort() : [''];
  await pool(files, cpus().length, async (file) => {
    const argv = recorder.run.map((a) => a.replaceAll('{file}', file));
    const t = await timed(argv, { ...opts, timeoutMs: TESTS_TIMEOUT_MS });
    if (t.timedOut) throw new QaError(`\`${argv.join(' ')}\` ran into the time limit`);
    const said = `${t.stdout}\n${t.stderr}`;
    const end = said.trimEnd().slice(-600);
    if (!recorder.through.test(said) && !set.tests.failingBefore.includes(file))
      throw new QaError(`\`${argv.join(' ')}\` did not run its tests to the end: ${end}`);
    // A test that fails ran all the same.
    if (t.code !== 0) console.log(`  ${file || name} has a test that fails: ${end}`);
  });

  const all = readdirSync(log).map((f) => JSON.parse(readFileSync(join(log, f), 'utf8')) as Ran);
  const sources = new Map<string, string[]>();
  const { files: ran, methods } = merge(all, recorder.sources, (path, line, method) => {
    const lines = sources.get(path) ?? readFileSync(join(pristine.root, path), 'utf8').split('\n');
    sources.set(path, lines);
    return nameLine(lines, line, method);
  });
  if (methods.length === 0) throw new QaError(`${name}: no function was seen running`);
  const kept = spread(methods, recorder.most);
  ok(`${name}: ${methods.length} functions ran in ${ran.length} test files; ${kept.length} kept`);
  return { name, repo: set.repo, functions: methods.length, files: ran, methods: kept };
}

export async function recordSets(names: string[]): Promise<number> {
  for (const name of names.length ? names : Object.keys(RECORDERS)) {
    await writeRanSet(await record(name));
    ok(`${ranPath(name)} is written`);
  }
  return 0;
}
