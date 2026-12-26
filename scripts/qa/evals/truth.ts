/**
 * `bin/qa truth [set...] [--write] [--jobs N]` — where the truths of evals/tasks come from.
 *
 * In a scratch copy of the pinned repo, with the repo's own tests:
 * - `tests`: the method is made to raise, and the test files that fail are the truth. Twice,
 *   so that a flaky test cannot become one. `--write` stores the result, otherwise it is
 *   compared with what is stored.
 * - `callers`, `unused`: written by hand. The method is made to write down who calls it: a
 *   caller seen running that the truth lacks is an error, and so is a line that does not
 *   hold the name.
 *
 * It installs what the tests need from rubygems and npm, into the scratch directory.
 */
import { appendFileSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { ok, step } from '../../lib/log.ts';
import { scratchDir } from '../../lib/scratch.ts';
import { resolveTarget } from '../corpus.ts';
import { intFlag, parseArgs } from '../lib/args.ts';
import { timed } from '../lib/proc.ts';
import { only, QaError } from '../lib/stats.ts';
import { copyFiles, snapshotTree } from '../lib/workspace.ts';
import { type Method, normalizePlace, type Task, type TaskSet } from './tasks.ts';
import { loadTaskSets, pool, TASKS } from './tasks-run.ts';

const INSTALL_TIMEOUT_MS = 10 * 60_000;
const TEST_TIMEOUT_MS = 5 * 60_000;

/** `source` with `statement` as the first one of the method's body. */
export function withFirstStatement(source: string, m: Method, statement: string): string {
  const lines = source.split('\n');
  const signature = lines[m.line - 1];
  if (!signature?.includes(m.name))
    throw new QaError(
      `${m.file}:${m.line} does not define ${m.name}: ${signature ?? 'no such line'}`,
    );
  lines.splice(m.opens ?? m.line, 0, statement);
  return lines.join('\n');
}

/**
 * Callers seen running, one `path:line` of the copy each, against a truth written by hand.
 * The recording statement is one more line in the method's own file: calls below it sit one
 * line lower there. `inserted` lists where, per file.
 */
export function unlistedCallers(
  task: Task,
  seen: string[],
  root: string,
  inserted: Map<string, number[]>,
): string[] {
  const places = seen.flatMap((s) => {
    const place = normalizePlace(s, root);
    const at = place.lastIndexOf(':');
    const file = place.slice(0, at);
    const line = Number(place.slice(at + 1));
    // Compiled templates, libraries: nothing of the repo's to list.
    if (file.startsWith('/') || !Number.isInteger(line) || file.includes('(')) return [];
    const above = (inserted.get(file) ?? []).toSorted((a, b) => a - b);
    let shift = 0;
    for (const after of above) if (line > after + shift + 1) shift++;
    return [`${file}:${line - shift}`];
  });
  const scope = new RegExp(task.scope ?? '');
  return only(new Set(places.filter((p) => scope.test(p))), new Set(task.truth));
}

/** Truth lines of the pinned tree that name neither the method nor an alias. */
export function linesWithoutName(task: Task, lineAt: (place: string) => string | undefined) {
  if (task.kind === 'tests' || !task.method) return [];
  const names = [task.method.name, ...(task.aliases ?? [])];
  return task.truth.filter((p) => !names.some((n) => lineAt(p)?.includes(n)));
}

interface Copy {
  root: string;
  env: Record<string, string>;
}

/** The set's test files that fail in `copy`. */
async function failingFiles(set: TaskSet, copy: Copy, scratch: string, jobs: number) {
  const { files, run, failing } = set.tests;
  const opts = { cwd: copy.root, env: copy.env, scratch, timeoutMs: TEST_TIMEOUT_MS };
  if (failing) {
    const t = await timed(run, opts);
    if (t.timedOut) throw new QaError(`${set.name}: the tests ran into the time limit`);
    const named = [...`${t.stdout}\n${t.stderr}`.matchAll(new RegExp(failing, 'gm'))];
    if (t.code !== 0 && named.length === 0)
      throw new QaError(`${set.name}: the tests failed and named no file: ${t.stderr.slice(-400)}`);
    return new Set(named.map((m) => m[1] as string));
  }
  const all = [...new Bun.Glob(files).scanSync(copy.root)].sort();
  if (all.length === 0) throw new QaError(`${set.name}: no test file matches ${files}`);
  const failed = new Set<string>();
  await pool(all, jobs, async (file) => {
    const t = await timed(
      run.map((a) => a.replaceAll('{file}', file)),
      opts,
    );
    if (t.code !== 0) failed.add(file);
  });
  return failed;
}

const sorted = (s: Set<string>) => [...s].sort();

async function truthOf(set: TaskSet, jobs: number): Promise<{ tasks: Task[]; problems: string[] }> {
  using scratch = scratchDir('eval-truth-');
  const target = await resolveTarget(set.repo.split('@')[0] as string);
  const pristine = await snapshotTree(target.root, join(scratch.dir, 'pristine'), target.subdir);
  const root = join(scratch.dir, 'copy');
  copyFiles(pristine.root, pristine.files, root);
  const fill = (s: string) => s.replaceAll('{scratch}', scratch.dir);
  const env = Object.fromEntries(Object.entries(set.tests.env ?? {}).map(([k, v]) => [k, fill(v)]));
  const copy = { root, env };
  for (const argv of set.tests.prepare) {
    step(`${set.name}: ${argv.join(' ')}`);
    const t = await timed(argv, {
      cwd: root,
      env,
      scratch: scratch.dir,
      timeoutMs: INSTALL_TIMEOUT_MS,
    });
    if (t.code !== 0) throw new QaError(`\`${argv.join(' ')}\` failed: ${t.stderr.slice(-400)}`);
  }
  const problems: string[] = [];
  const failing = () => failingFiles(set, copy, scratch.dir, jobs);
  const original = (file: string) => readFileSync(join(pristine.root, file), 'utf8');
  const before = new Set(set.tests.failingBefore);

  step(`${set.name}: the tests of the untouched pin`);
  const base = await failing();
  if (sorted(base).join() !== sorted(before).join())
    problems.push(`failingBefore should be ${JSON.stringify(sorted(base))}`);

  const tasks: Task[] = [];
  for (const task of set.tasks) {
    if (task.kind !== 'tests' || !task.method) {
      tasks.push(task);
      continue;
    }
    step(`${set.name}/${task.id}: ${task.method.name} raises`);
    const path = join(root, task.method.file);
    writeFileSync(
      path,
      withFirstStatement(original(task.method.file), task.method, set.tests.break),
    );
    const [first, second] = [await failing(), await failing()];
    writeFileSync(path, original(task.method.file));
    if (sorted(first).join() !== sorted(second).join())
      throw new QaError(
        `${set.name}/${task.id}: two runs differ, a test is flaky: ${[...only(first, second), ...only(second, first)]}`,
      );
    const truth = only(first, base);
    if (truth.join() !== task.truth.toSorted().join())
      problems.push(`${task.id}: the files that fail are ${truth.join(' ')}`);
    tasks.push({ ...task, truth });
  }

  const listened = set.tasks.filter((t) => t.kind !== 'tests' && t.method);
  const logs = join(scratch.dir, 'callers');
  mkdirSync(logs);
  const inserted = new Map<string, number[]>();
  // From the bottom of each file up, so that one insertion does not move the next.
  for (const { id, method: m } of listened.toSorted(
    (a, b) => (b.method?.line ?? 0) - (a.method?.line ?? 0),
  ) as Array<Task & { method: Method }>) {
    const path = join(root, m.file);
    const log = join(logs, id);
    appendFileSync(log, '');
    const statement = set.tests.record.replaceAll('{log}', log);
    writeFileSync(path, withFirstStatement(readFileSync(path, 'utf8'), m, statement));
    inserted.set(m.file, [...(inserted.get(m.file) ?? []), m.opens ?? m.line]);
  }
  if (listened.length) step(`${set.name}: who calls ${listened.map((t) => t.method?.name)}`);
  const listening = listened.length ? await failing() : base;
  if (sorted(listening).join() !== sorted(base).join())
    problems.push(`listening broke tests of its own: ${only(listening, base)}`);
  for (const task of set.tasks.filter((t) => t.kind !== 'tests')) {
    const lineAt = (place: string) => {
      const [file, line] = place.split(':') as [string, string];
      return existsSync(join(pristine.root, file))
        ? original(file).split('\n')[Number(line) - 1]
        : undefined;
    };
    for (const p of linesWithoutName(task, lineAt))
      problems.push(`${task.id}: ${p} does not name ${task.method?.name}: ${lineAt(p)?.trim()}`);
    if (!listened.includes(task)) {
      console.log(`  ${task.id}: by hand alone`);
      continue;
    }
    const seen = readFileSync(join(logs, task.id), 'utf8').split('\n').filter(Boolean);
    const unlisted = unlistedCallers(task, seen, root, inserted);
    if (unlisted.length)
      problems.push(`${task.id}: callers the truth lacks: ${unlisted.join(', ')}`);
    const quiet = unlistedCallers({ ...task, truth: [] }, seen, root, inserted);
    const silent = task.truth.filter((t) => !quiet.includes(t));
    console.log(
      `  ${task.id}: ${task.truth.length - silent.length} of ${task.truth.length} seen running` +
        (silent.length ? `; by hand alone: ${silent.join(', ')}` : ''),
    );
  }
  return { tasks, problems };
}

export async function truthMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--jobs'], ['--write']);
  const jobs = intFlag(p, '--jobs', 2);
  let wrong = 0;
  for (const set of await loadTaskSets(p.positional)) {
    const { tasks, problems } = await truthOf(set, jobs);
    if (p.switches.has('--write')) {
      await Bun.write(
        join(TASKS, `${set.name}.json`),
        `${JSON.stringify({ ...set, tasks }, null, 2)}\n`,
      );
      ok(`${set.name}: the computed truths are stored; format the file with bin/fmt`);
    }
    for (const x of problems) console.log(`  ✗ ${set.name}: ${x}`);
    if (problems.length === 0) ok(`${set.name}: every truth holds`);
    wrong += problems.length;
  }
  return wrong ? 1 : 0;
}
