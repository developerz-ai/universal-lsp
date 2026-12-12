#!/usr/bin/env bun
import { Glob } from 'bun';
/**
 * The gate. Three tiers — run the tightest one that answers your question:
 *
 *   bin/check --files <paths>   after each edit      format + guards on those files
 *   bin/check --changed         after a slice        the affected subsystems only
 *   bin/check                   once, before push    everything, sanitizers included
 *
 * Do NOT reflexively run the full gate: it configures four build trees (dev,
 * graph-lite standalone, release, asan) and runs the suite twice, once under
 * ASan + UBSan. Run it once, before pushing.
 *
 * Fail one, fix one: the run stops at the first failing step. Re-run only that
 * command after the fix — re-running the chain wastes the fast tiers on a
 * known-failing state.
 */
import { computeAffected } from './lib/affected.ts';
import { createCheckLog } from './lib/check-log.ts';
import { run } from './lib/cmd.ts';

import { CUTOVER_DOC } from './lib/dz-cutover.ts';
import { GATE_STEPS, type GateStep, stepCommand } from './lib/gate.ts';
import { changedFiles, REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, step } from './lib/log.ts';
import { budgetLine, planGateWorkers } from './lib/mem-budget.ts';
import { NarrowError, narrowToFiles, repoPaths } from './lib/narrow.ts';

// The test presets leave `jobs` unset, and CMake >= 3.29 reads `jobs: 0` as
// every test at once. Caller-set levels win; otherwise size from the cgroup
// memory budget, clamped to the CPU count.
const workers = planGateWorkers();
process.env.CTEST_PARALLEL_LEVEL ??= String(workers.ctestWorkers);
process.env.CMAKE_BUILD_PARALLEL_LEVEL ??= String(workers.cmakeWorkers);
const budget = budgetLine({
  ...workers,
  ctestWorkers: Number(process.env.CTEST_PARALLEL_LEVEL),
  cmakeWorkers: Number(process.env.CMAKE_BUILD_PARALLEL_LEVEL),
});
console.log(budget);

const argv = process.argv.slice(2);
const fileIndex = argv.indexOf('--files');
// bin/check cds to the checkout root; BIN_CHECK_CWD is where it was typed.
const files = repoPaths(
  fileIndex === -1 ? [] : argv.slice(fileIndex + 1).filter((a) => !a.startsWith('--')),
  REPO_ROOT,
  process.env.BIN_CHECK_CWD ?? REPO_ROOT,
);
if (fileIndex !== -1 && files.length === 0) {
  throw new NarrowError('bin/check --files needs at least one path');
}
const scoped = argv.includes('--changed');
const fast = argv.includes('--fast') || scoped || files.length > 0;

let steps: GateStep[] = GATE_STEPS.filter((s) => (fast ? s.scope !== 'full' : true));
let selection = 'full gate';

if (files.length > 0) {
  selection = `files: ${files.join(' ')}`;
  const tests = new Map<string, string>();
  for await (const t of new Glob('scripts/**/*.test.ts').scan({ cwd: REPO_ROOT }))
    tests.set(t, await Bun.file(`${REPO_ROOT}/${t}`).text());
  const contract = await Bun.file(`${REPO_ROOT}/${CUTOVER_DOC}`).text();
  steps = narrowToFiles(steps, files, tests, contract);
} else if (scoped) {
  const changed = await changedFiles();
  const affected = computeAffected(changed);
  selection = `changed: ${changed.length} file(s) → ${affected.subsystems.join(', ') || 'no build'}`;
  if (!affected.buildNeeded) steps = steps.filter((s) => s.scope === 'always');
}

step(`${selection} ${dim(`${steps.length} steps`)}`);

// Every run keeps its full output in its own file under this checkout:
// tmp/check/<start>-<pid>.log. Agents sharing one scratch directory used to
// redirect the gate into the same fixed-name file and read each other's verdicts.
using log = createCheckLog(
  REPO_ROOT,
  `${new Date().toISOString().replace(/[:.]/g, '-')}-${process.pid}.log`,
);
log.write(`${selection}\n${budget}\n${steps.map((s) => stepCommand(s)).join('\n')}`);
console.log(dim(`full output: ${log.path}`));

const started = Date.now();
for (const s of steps) {
  const at = Date.now();
  const result = await run(s.argv, REPO_ROOT);
  const secs = ((Date.now() - at) / 1000).toFixed(1);
  log.write(
    `\n== ${stepCommand(s)} (exit ${result.code}, ${secs}s)\n${result.stdout}${result.stderr}`,
  );

  if (result.code !== 0) {
    fail(`${s.label} ${dim(`${secs}s`)}`);
    console.error(result.stdout.trimEnd());
    console.error(result.stderr.trimEnd());
    console.error(`\nRe-run just this step: ${stepCommand(s)}\nFull output: ${log.path}`);
    process.exit(result.code);
  }
  ok(`${s.label} ${dim(`${secs}s`)}`);
}

ok(`gate green ${dim(`${((Date.now() - started) / 1000).toFixed(1)}s`)} ${dim(log.path)}`);
log.write('gate green');
