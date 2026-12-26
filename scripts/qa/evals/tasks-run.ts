/**
 * `bin/qa tasks [set...] --model a[,b] [--arm a,b] [--runs N] [--into file.json] | --dry-run | --report file`
 *
 * Runs each task of evals/tasks headless, without ulsp, with it, and with it and its
 * instructions, and scores the answer against the set's truth. No judge: every answer is a list, a place or a
 * word. A model costs money and never answers twice alike, so this is run by hand, before a
 * release, never by the gate, CI or a schedule.
 *
 * Every finished run is written to `--into` at once (default tmp/qa/<date>/tasks.json), and a
 * run the file already holds is not paid for again. Transcripts land beside the default file.
 */
import { existsSync, mkdirSync, readdirSync, realpathSync, writeFileSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

import { has, run as sh } from '../../lib/cmd.ts';
import { ok, step } from '../../lib/log.ts';
import { scratchDir } from '../../lib/scratch.ts';
import { resolveTarget } from '../corpus.ts';
import { loadManifest } from '../corpus-manifest.ts';
import { intFlag, parseArgs } from '../lib/args.ts';
import { REPO_ROOT, reportDir, ulspBin, writeReport } from '../lib/paths.ts';
import { timed } from '../lib/proc.ts';
import { QaError } from '../lib/stats.ts';
import { markdownTable, ms } from '../lib/table.ts';
import { ulsp } from '../lib/ulsp.ts';
import { changedFiles, copyFiles, fileDigests, snapshotTree } from '../lib/workspace.ts';
import { type ArmSetup, armProblem, armSetup, sessionArgv, sessionEnv } from './session.ts';
import { type Arm, parseTranscript } from './suite.ts';
import {
  normalizePlace,
  parseAnswer,
  promptFor,
  score,
  summarizeTasks,
  TASK_ARMS,
  type Task,
  type TaskArm,
  type TaskRow,
  type TaskSet,
  validateTaskSet,
} from './tasks.ts';

export const TASKS = join(REPO_ROOT, 'evals/tasks');
const INSTRUCTIONS = join(REPO_ROOT, 'packaging/agents/claude-code/CLAUDE.md');
const INIT_TIMEOUT_MS = 10 * 60_000;
const RUN_TIMEOUT_MS = 5 * 60_000;
const MAX_TURNS = 30;
const JOBS = 3;

export interface TaskReport {
  date: string;
  /** `ulsp --version` and `claude --version`: what was measured, and by what. */
  ulsp: string;
  claude: string;
  /** sha256 of each set file the rows were scored against. */
  sets: Record<string, string>;
  rows: TaskRow[];
}

export async function setSha256(name: string): Promise<string> {
  const text = await Bun.file(join(TASKS, `${name}.json`)).text();
  return new Bun.CryptoHasher('sha256').update(text).digest('hex');
}

/** The checked-in sets, or the `names` of them; throws when one of them is invalid. */
export async function loadTaskSets(names: string[] = []): Promise<TaskSet[]> {
  const corpus = (await loadManifest()).repos;
  const known = readdirSync(TASKS)
    .filter((f) => f.endsWith('.json'))
    .map((f) => basename(f, '.json'))
    .sort();
  const absent = names.filter((n) => !known.includes(n));
  if (absent.length)
    throw new QaError(`no task set ${absent.join(', ')} (known: ${known.join(', ')})`);
  const sets: TaskSet[] = [];
  const errors: string[] = [];
  for (const name of names.length ? names : known) {
    const set = (await Bun.file(join(TASKS, `${name}.json`)).json()) as TaskSet;
    if (set.name !== name) errors.push(`evals/tasks/${name}.json: its name is "${set.name}"`);
    errors.push(...validateTaskSet(set, corpus));
    sets.push(set);
  }
  if (errors.length) throw new QaError(`task sets are invalid:\n  ${errors.join('\n  ')}`);
  return sets;
}

/**
 * Runs `fn` over `items`, at most `jobs` at a time. After the first failure none begins, and it is
 * thrown when those that had begun are done.
 */
export async function pool<T>(items: T[], jobs: number, fn: (item: T) => Promise<void>) {
  const queue = [...items];
  const worker = async () => {
    for (let item = queue.shift(); item !== undefined; item = queue.shift()) {
      try {
        await fn(item);
      } catch (error) {
        queue.length = 0;
        throw error;
      }
    }
  };
  const workers = Array.from({ length: Math.min(jobs, items.length) }, worker);
  const failed = (await Promise.allSettled(workers)).find((w) => w.status === 'rejected');
  if (failed) throw failed.reason;
}

/** The tree an arm works in, and what was in it before the first run. */
interface Copy {
  root: string;
  cfg: string;
  setup: ArmSetup;
  digests: Map<string, string>;
}

/** Throws when an agent changed the copy it shares: neither this answer nor the next is of the set's tree. */
export async function requireUntouched(
  key: string,
  copy: Pick<Copy, 'root' | 'digests'>,
  files: string[],
): Promise<void> {
  const changed = changedFiles(copy.digests, await fileDigests(copy.root, files));
  if (changed.length === 0) return;
  const more = changed.length > 3 ? ` and ${changed.length - 3} more` : '';
  throw new QaError(
    `${key}: ${changed.slice(0, 3).join(', ')}${more} changed in the copy its runs share: not stored; ` +
      'the same command makes a new copy, and goes on after the runs that are',
  );
}

/** Means over the runs of a line. */
const PER_RUN = ['calls', 'tokens read', 'written', 'cost', 'wall'];

const percent = (x: number | null) => (x === null ? null : `${Math.round(x * 100)}%`);

export function printReport(report: TaskReport): void {
  const table = (head: string, groupOf: (r: TaskRow) => string) =>
    console.log(
      `\n${markdownTable(
        [head, 'arm', 'right', 'asked ulsp', 'precision', 'recall', ...PER_RUN],
        summarizeTasks(report.rows, groupOf).map((s) => [
          s.group,
          s.arm,
          `${s.right}/${s.runs}`,
          `${s.asked}/${s.runs}`,
          percent(s.precision),
          percent(s.recall),
          s.calls.toFixed(1),
          Math.round(s.contextTokens),
          Math.round(s.outputTokens),
          s.costUsd === null ? null : `${(s.costUsd * 100).toFixed(2)} ¢`,
          ms(s.wallMs),
        ]),
      )}`,
    );
  table('model, set', (r) => `${r.model}, ${r.set}`);
  table('model, kind', (r) => `${r.model}, ${r.kind}`);
  table('model, task', (r) => `${r.model}, ${r.set}/${r.task}`);
  console.log('\nWrong answers:');
  for (const r of report.rows.filter((x) => !x.right)) {
    const why = r.answer === null ? `no answer (${r.ended})` : '';
    const missed = r.missed.length ? `missed ${r.missed.join(' ')}` : '';
    const extra = r.extra.length ? `extra ${r.extra.join(' ')}` : '';
    const what = [why, missed, extra].filter(Boolean).join('; ');
    console.log(`- ${r.model} ${r.set}/${r.task} ${r.arm} #${r.run}: ${what}`);
  }
}

const version = async (argv: string[]) => {
  const res = await sh(argv);
  if (res.code !== 0) throw new QaError(`\`${argv.join(' ')}\` failed: ${res.stderr.trim()}`);
  return res.stdout.trim();
};

/** The report to add to: a new one, or the file's, when it measured the same things. */
async function openReport(path: string, sets: TaskSet[], bin: string): Promise<TaskReport> {
  const hashes = Object.fromEntries(
    await Promise.all(sets.map(async (s) => [s.name, await setSha256(s.name)] as const)),
  );
  const now = {
    ulsp: await version([bin, '--version']),
    claude: await version(['claude', '--version']),
  };
  if (!existsSync(path))
    return { date: new Date().toISOString().slice(0, 10), ...now, sets: hashes, rows: [] };
  const old = (await Bun.file(path).json()) as TaskReport;
  for (const k of ['ulsp', 'claude'] as const)
    if (old[k] !== now[k])
      throw new QaError(
        `${path} measured ${k} ${old[k]}, this is ${now[k]}: write to another file`,
      );
  for (const [name, hash] of Object.entries(hashes))
    if ((old.sets[name] ?? hash) !== hash)
      throw new QaError(
        `${path} was scored against another evals/tasks/${name}.json: write to another file`,
      );
  return { ...old, sets: { ...old.sets, ...hashes } };
}

interface Job {
  task: Task;
  arm: TaskArm;
  model: string;
  run: number;
}

export async function tasksMain(args: string[]): Promise<number> {
  const p = parseArgs(
    args,
    ['--model', '--arm', '--runs', '--into', '--report', '--task'],
    ['--dry-run'],
  );
  if (p.values['--report']) {
    printReport((await Bun.file(p.values['--report']).json()) as TaskReport);
    return 0;
  }
  const sets = await loadTaskSets(p.positional);
  const known = sets.flatMap((x) => x.tasks.map((t) => t.id));
  const chosen = p.values['--task']?.split(',') ?? known;
  const strange = chosen.filter((id) => !known.includes(id));
  if (strange.length)
    throw new QaError(`no task ${strange.join(', ')} (known: ${known.join(', ')})`);
  const arms = (p.values['--arm']?.split(',') ?? [...TASK_ARMS]) as TaskArm[];
  if (arms.some((a) => !TASK_ARMS.includes(a)))
    throw new QaError(`--arm takes ${TASK_ARMS.join(', ')}, got ${arms.join(', ')}`);
  const runs = intFlag(p, '--runs', 2);
  if (p.switches.has('--dry-run')) {
    const rows = sets.map((s) => [
      s.name,
      s.repo,
      s.tasks.length,
      s.tasks.length * arms.length * runs,
    ]);
    console.log(markdownTable(['set', 'repo', 'tasks', 'agent runs per model'], rows));
    ok(`${sets.length} task sets valid — no model was called`);
    return 0;
  }
  if (process.env.CI) throw new QaError('agent runs cost money: by hand only, never in CI');
  const models = p.values['--model']?.split(',').filter(Boolean) ?? [];
  if (models.length === 0) throw new QaError('--model names what to measure: --model a[,b]');
  if (!(await has('claude'))) throw new QaError('the `claude` CLI is not on PATH: nothing was run');

  const bin = ulspBin();
  const instructions = await Bun.file(INSTRUCTIONS).text();
  const day = reportDir(new Date());
  const path = resolve(p.values['--into'] ?? join(day, 'tasks.json'));
  mkdirSync(dirname(path), { recursive: true });
  const transcripts = join(day, 'transcripts');
  mkdirSync(transcripts, { recursive: true });
  const report = await openReport(path, sets, bin);
  const keyOf = (set: string, j: { model: string; arm: string; run: number }, task: string) =>
    [j.model, set, task, j.arm, j.run].join('.');
  const done = new Set(report.rows.map((r) => keyOf(r.set, r, r.task)));

  for (const set of sets) {
    const jobs: Job[] = models
      .flatMap((model) =>
        Array.from({ length: runs }, (_, i) =>
          set.tasks.flatMap((task) => arms.map((arm) => ({ task, arm, model, run: i + 1 }))),
        ).flat(),
      )
      .filter((j) => chosen.includes(j.task.id) && !done.has(keyOf(set.name, j, j.task.id)));
    if (jobs.length === 0) continue;
    // Not named after ulsp: the agent sees the path, and the baseline must not hear of it.
    using scratch = scratchDir('agent-eval-');
    const base = realpathSync(scratch.dir);
    const target = await resolveTarget(set.repo.split('@')[0] as string);
    const source = await snapshotTree(target.root, join(base, 'source'), target.subdir);
    const cacheHome = join(base, 'cache');
    // One copy for the arms that index it, one for the baseline.
    const copies = new Map<Arm, Copy>();
    for (const [dir, arm] of [
      ['a', 'grep-baseline'],
      ['b', 'ulsp'],
    ] as const) {
      const root = join(base, dir, set.name);
      copyFiles(source.root, source.files, root);
      const setup = armSetup(arm, bin, cacheHome);
      const cfg = join(base, `mcp-${dir}.json`);
      writeFileSync(cfg, JSON.stringify(setup.config));
      if (arm === 'ulsp') {
        const ctx = { bin, root, cacheHome, scratch: base, timeoutMs: INIT_TIMEOUT_MS };
        const init = await ulsp(ctx, 'init');
        if (init.problem) throw new QaError(`ulsp init of ${set.name}: ${init.problem}`);
      }
      copies.set(arm, { root, cfg, setup, digests: await fileDigests(root, source.files) });
    }
    await pool(jobs, JOBS, async (job) => {
      const tools = job.arm === 'ulsp-told' ? 'ulsp' : job.arm;
      const copy = copies.get(tools) as Copy;
      const { root, cfg, setup } = copy;
      const key = keyOf(set.name, job, job.task.id);
      const t = await timed(
        sessionArgv(setup, cfg, promptFor(job.task), {
          model: job.model,
          maxTurns: MAX_TURNS,
          instructions: job.arm === 'ulsp-told' ? instructions : undefined,
        }),
        { cwd: root, env: sessionEnv(process.env), scratch: base, timeoutMs: RUN_TIMEOUT_MS },
      );
      writeFileSync(join(transcripts, `${key}.jsonl`), t.stdout);
      await requireUntouched(key, copy, source.files);
      const record = parseTranscript(t.stdout, t.ms, setup.mcpPrefix);
      const wrongArm = armProblem(tools, record);
      if (wrongArm) throw new QaError(`${key}: ${wrongArm}: ${t.stderr.trim().slice(0, 300)}`);
      const heard = job.arm === 'grep-baseline' && /ulsp|codegraph/i.exec(t.stdout);
      if (heard) throw new QaError(`${key}: the baseline's transcript names "${heard[0]}"`);
      const ended = t.timedOut ? 'timeout' : (record.ended ?? `exit ${t.code}`);
      if (!t.timedOut && record.ended === null)
        throw new QaError(
          `${key}: the session broke off, nothing to score: ${t.stderr.slice(0, 300)}`,
        );
      const answer = parseAnswer(record.answer)?.map((a) => normalizePlace(a, root)) ?? null;
      const ignore = job.task.kind === 'tests' ? set.tests.failingBefore : [];
      const verdict = score(job.task, answer, ignore);
      report.rows.push({
        set: set.name,
        task: job.task.id,
        kind: job.task.kind,
        model: job.model,
        arm: job.arm,
        run: job.run,
        ...verdict,
        answer,
        ended,
        calls: record.toolCalls,
        inputTokens: record.inputTokens,
        cacheReadTokens: record.cacheReadTokens,
        outputTokens: record.outputTokens,
        costUsd: record.costUsd,
        wallMs: Math.round(record.wallMs),
      });
      writeReport(path, report);
      step(`${key}: ${verdict.right ? 'right' : 'wrong'}, ${ms(record.wallMs)}`);
    });
  }
  printReport(report);
  ok(`runs in ${path}, transcripts in ${transcripts}`);
  return 0;
}
