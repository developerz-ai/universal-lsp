#!/usr/bin/env bun
import { existsSync } from 'node:fs';
import { Glob } from 'bun';
/**
 * The gate. Three tiers — run the tightest one that answers your question:
 *
 *   bin/check --files <paths>   after each edit      format + guards on those files
 *   bin/check --changed         before a push        the changed files; the dev suite when they reach it
 *   bin/check                   before a release     everything, sanitizers included
 *   bin/check --deep            one machine for what deep.yml does before a release: fuzz, soak, TSan, SCIP
 *
 * Do NOT reflexively run the full gate: it configures five build trees (dev, dev-lite,
 * graph-lite standalone, release, asan) and runs the suite twice, once under
 * ASan + UBSan. No push needs it: the pull request's CI does that work.
 *
 * Fail one, fix one: the run stops at the first failing step. Re-run only that
 * command after the fix — re-running the chain wastes the fast tiers on a
 * known-failing state.
 */
import { computeAffected, UNKNOWN_BASE } from './lib/affected.ts';
import { lockBuild, onRunner } from './lib/build-turn.ts';
import { createCheckLog } from './lib/check-log.ts';
import { cli, usageExit } from './lib/cli.ts';
import { run, shellWord, stillRunning } from './lib/cmd.ts';
import { DEEP_STEPS, deepJobs, stepsOfJob } from './lib/deep.ts';
import { CUTOVER_DOC } from './lib/dz-cutover.ts';
import {
  GATE_STEPS,
  type GateStep,
  SCRIPT_TESTS_TREE,
  stepCommand,
  whyNotRun,
} from './lib/gate.ts';
import { changedFiles, REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, step, warn } from './lib/log.ts';
import { budgetLine, planEnv, planWorkers } from './lib/mem-budget.ts';
import { narrowToChange, narrowToFiles } from './lib/narrow.ts';
import { repoPaths } from './lib/repo-paths.ts';
import { lockTree, type TreeLock } from './lib/tree-lock.ts';
import { unfetchedGrammars } from './lint/grammar-array-aliasing.ts';

const USAGE =
  'bin/check [--changed | --files <paths>... | --fast | --deep [--group <job>]] [--from <step>]';
const STEP_IDS = [...GATE_STEPS, ...DEEP_STEPS].map(({ id }) => id);
const {
  args: given,
  switches,
  values,
} = cli({
  usage: USAGE,
  about:
    '--files  after each edit: format + guards on those files\n' +
    '--changed  before a push: the changed files, and the dev build and suite when they reach it\n' +
    '--fast  everything but the release and sanitizer builds\n' +
    'no flag  before a release, or to reproduce a red job: everything (17-47 min)\n' +
    '--deep  what .github/workflows/deep.yml runs before a release, here, one after another (hours)\n' +
    `--group  one job of it: ${deepJobs()
      .map(({ group }) => group)
      .join(' ')}\n` +
    `--from  go on after a failed step was fixed; never a full gate. Steps:\n  ${STEP_IDS.join(' ')}`,
  switches: ['--changed', '--files', '--fast', '--deep'],
  valued: ['--from', '--group'],
  args: [0, Number.POSITIVE_INFINITY],
});
const narrowed = switches.has('--files');
const scoped = switches.has('--changed');
const deep = switches.has('--deep');
if (narrowed && scoped) usageExit('--files and --changed together', USAGE);
if (deep && switches.size > 1) usageExit('--deep beside another tier', USAGE);
const group = values['--group'];
if (group !== undefined && !deep) usageExit('--group without --deep', USAGE);
const deepSteps = group === undefined ? DEEP_STEPS : stepsOfJob(group);
if (deepSteps === undefined)
  usageExit(
    `no job '${group}': ${deepJobs()
      .map((job) => job.group)
      .join(', ')}`,
    USAGE,
  );
if (narrowed !== given.length > 0)
  usageExit(narrowed ? '--files needs at least one path' : `'${given[0]}' without --files`, USAGE);
const fast = switches.has('--fast') || scoped || narrowed;

// Workers sized from the memory this box may use; a level the caller set wins.
const plan = planWorkers();
Object.assign(process.env, planEnv(plan));
const budget = budgetLine(plan, process.env);

// bin/check cds to the checkout root; BIN_CHECK_CWD is where it was typed.
const files = repoPaths(given, REPO_ROOT, process.env.BIN_CHECK_CWD ?? REPO_ROOT);

let steps: GateStep[] = deep
  ? deepSteps
  : GATE_STEPS.filter((s) => (fast ? s.scope !== 'full' : true));
let selection = deep
  ? `deep run${group === undefined ? '' : `, ${group}`} (not the gate)`
  : 'full gate';

/** `steps` as `narrow` has them for these files, with what it reads the script tests by. */
async function narrowedBy(narrow: typeof narrowToFiles, these: string[]): Promise<GateStep[]> {
  const tests = new Map<string, string>();
  for await (const t of new Glob('scripts/**/*.test.ts').scan({ cwd: REPO_ROOT }))
    tests.set(t, await Bun.file(`${REPO_ROOT}/${t}`).text());
  const contract = await Bun.file(`${REPO_ROOT}/${CUTOVER_DOC}`).text();
  const gone = new Set(these.filter((file) => !existsSync(`${REPO_ROOT}/${file}`)));
  return narrow(steps, these, tests, contract, gone);
}

if (narrowed) {
  selection = `files: ${files.join(' ')}`;
  steps = await narrowedBy(narrowToFiles, files);
} else if (scoped) {
  const changed = await changedFiles();
  if (changed.length === 0) {
    ok('nothing here differs from origin/main: nothing to check');
    process.exit(0);
  }
  const affected = computeAffected(changed);
  selection = `changed: ${changed.length} file(s) → ${affected.subsystems.join(', ') || 'no build'}`;
  if (!affected.buildNeeded) steps = steps.filter((s) => s.scope === 'always');
  if (!changed.includes(UNKNOWN_BASE)) steps = await narrowedBy(narrowToChange, changed);
}

const from = values['--from'];
if (from !== undefined) {
  const at = steps.findIndex(({ id }) => id === from);
  if (at < 0)
    usageExit(
      STEP_IDS.includes(from)
        ? `this run has no step '${from}'`
        : `no step '${from}': ${STEP_IDS.join(', ')}`,
      USAGE,
    );
  selection += `, from '${from}' on: ${at} earlier step(s) NOT run`;
  steps = steps.slice(at);
}

// A fresh machine: the guards read the pinned grammars, so fetch them first
// rather than fail on them half a minute in. CI's guards job does the same.
const unfetched = await unfetchedGrammars();
if (unfetched.length > 0 && steps.some((s) => s.id === 'guards')) {
  const label = `fetch ${unfetched.length} pinned grammar(s) missing from the CPM cache`;
  console.log(`${label}: bin/dev deps`);
  steps = [{ id: 'deps', label, argv: ['bin/dev', 'deps'], scope: 'always' }, ...steps];
}

if (deep) {
  // A release goes by its verdict: green without what this machine lacks would prove nothing. Said
  // before the hours, not after them. What deep.ts itself leaves out is named at the end.
  const missing = steps
    .filter(({ leftOut }) => leftOut === undefined)
    .flatMap((s) => whyNotRun(s) ?? []);
  for (const why of missing) fail(why);
  if (missing.length > 0) process.exit(1);
}

step(`${selection} ${dim(`${steps.length} steps`)}`);
console.log(dim(budget));

const STILL_RUNNING_MS = 30_000;

// Every run keeps its full output in its own file under this checkout:
// tmp/check/<start>-<pid>.log. Agents sharing one scratch directory used to
// redirect the gate into the same fixed-name file and read each other's verdicts.
using log = createCheckLog(
  REPO_ROOT,
  `${new Date().toISOString().replace(/[:.]/g, '-')}-${process.pid}.log`,
);
log.write(`${selection}\n${budget}\n${steps.map((s) => stepCommand(s)).join('\n')}`);
console.log(dim(`full output: ${log.path}`));

const typedIn = process.env.BIN_CHECK_CWD ?? REPO_ROOT;
/** A command to paste where this one was typed. */
const command = (argv: string[]) =>
  `${typedIn === REPO_ROOT ? '' : `cd ${shellWord(REPO_ROOT)} && `}${argv.map(shellWord).join(' ')}`;
/** This same run from step `id` on; from its start when `id` is not a gate step. */
const goOn = (id: string) =>
  command([
    'bin/check',
    ...switches,
    ...(group === undefined ? [] : ['--group', group]),
    ...files,
    ...(STEP_IDS.includes(id) ? ['--from', id] : from === undefined ? [] : ['--from', from]),
  ]);
const started = Date.now();
const spent: Array<[seconds: number, label: string]> = [];
/** Steps this machine does not run, named again in the verdict: nobody scrolls up past a green. */
const notRun: string[] = [];
/** Held from the configure to the last test: a build in between would replace the binaries under ctest. */
const holdTree = (tree: string) =>
  tree === SCRIPT_TESTS_TREE
    ? lockTree(tree, 'bin/check')
    : lockBuild(tree, 'bin/check', scoped ? onRunner(['bin/check', '--changed']) : undefined);
let held: TreeLock | undefined;
let holding: string | undefined;
for (const s of steps) {
  const why = whyNotRun(s);
  if (why !== undefined) {
    warn(`NOT RUN: ${why}`);
    log.write(`\n== ${stepCommand(s)} (NOT RUN: ${why})`);
    notRun.push(why);
    continue;
  }
  if (s.tree !== holding) {
    held?.[Symbol.dispose]();
    held = s.tree === undefined ? undefined : await holdTree(s.tree);
    holding = s.tree;
  }
  const at = Date.now();
  const fds = s.argv[0] === 'cmake' ? held?.fds : undefined;
  // A step's output comes at its end: without a line now and then, a long one looks hung.
  const alive = stillRunning(s.label, STILL_RUNNING_MS);
  const result = await run(s.argv, REPO_ROOT, undefined, undefined, fds);
  alive[Symbol.dispose]();
  const secs = ((Date.now() - at) / 1000).toFixed(1);
  log.write(
    `\n== ${stepCommand(s)} (exit ${result.code}, ${secs}s)\n${result.stdout}${result.stderr}`,
  );

  if (result.code !== 0) {
    fail(`${s.label} ${dim(`${secs}s`)}`);
    console.error(result.stdout.trimEnd());
    console.error(result.stderr.trimEnd());
    console.error(
      `\nRe-run just this step: ${command(s.argv)}\n` +
        `Once it passes, go on from it: ${goOn(s.id)}\nFull output: ${log.path}`,
    );
    process.exit(result.code);
  }
  ok(`${s.label} ${dim(`${secs}s`)}`);
  spent.push([Number(secs), s.label]);
}

const total = dim(`${((Date.now() - started) / 1000).toFixed(1)}s`);
const slowest = spent.sort(([a], [b]) => b - a).slice(0, 3);
console.log(dim(`slowest: ${slowest.map(([secs, label]) => `${label} ${secs}s`).join(', ')}`));
if (notRun.length > 0) warn(`NOT RUN here:\n   ${notRun.join('\n   ')}`);
if (from === undefined && deep) {
  const verdict = group === undefined ? 'deep run green' : `${group} green; NOT the whole deep run`;
  ok(`${verdict} ${total} ${dim(log.path)}`);
  log.write(verdict);
} else if (from === undefined) {
  ok(`gate green ${total} ${dim(log.path)}`);
  log.write('gate green');
} else {
  // The steps before it ran on another tree, before the fix: nothing here proves they pass.
  const verdict = deep
    ? `green from '${from}' on; NOT the whole deep run`
    : `green from '${from}' on; NOT a gate: run bin/check before you push`;
  ok(`${verdict} ${total} ${dim(log.path)}`);
  log.write(verdict);
}
