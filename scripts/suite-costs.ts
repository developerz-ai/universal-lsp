#!/usr/bin/env bun
/**
 * Refresh the per-suite test costs the CI shards are balanced by.
 *
 *   (gh run view <run-id> --log; gh run view <other-run-id> --log) | bun run scripts/suite-costs.ts
 *
 * Feed it the logs of green CI runs: a test's cost is its mean across them. Each lane that ran
 * is measured apart (asan, dev, macos, windows: a suite's time differs by tree and by OS), and
 * the suites it did not run keep the cost they had. Writes scripts/lib/suite-costs.json, sorted.
 * Run it when the shards' Test steps drift more than a minute apart: the costs only balance
 * the shards, a suite missing from them still runs (scripts/lib/suite-shards.ts).
 */
import { cli } from './lib/cli.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { parseCtestLog } from './lib/suite-shards.ts';

/** How ci.yml names each lane's jobs (scripts/ci-shards.test.ts). */
export const LANE_JOBS = {
  asan: 'ASan + UBSan (',
  dev: 'Build + test (clang',
  macos: 'Portability (macos',
  windows: 'Portability (windows',
} as const;
const COSTS = `${REPO_ROOT}/scripts/lib/suite-costs.json`;

if (import.meta.main) {
  cli({
    usage: 'gh run view <run-id> --log | bun run scripts/suite-costs.ts',
    about: 'Rewrite scripts/lib/suite-costs.json from the ctest lines of a CI log on stdin.',
  });
  const lines = (await Bun.stdin.text()).split('\n');
  const table = (await Bun.file(COSTS).json()) as Record<string, Record<string, number>>;

  let measured = 0;
  for (const [lane, job] of Object.entries(LANE_JOBS)) {
    // `gh run view --log` starts every line with its job's name.
    const costs = parseCtestLog(lines.filter((line) => line.startsWith(job)).join('\n'));
    const count = Object.keys(costs).length;
    if (count === 0) continue;
    measured += count;
    const known = Object.entries({ ...table[lane], ...costs });
    table[lane] = Object.fromEntries(known.sort(([a], [b]) => (a < b ? -1 : 1)));
    const total = Object.values(costs).reduce((sum, cost) => sum + cost, 0);
    ok(`${lane}: ${count} suite(s), ${total.toFixed(0)} s in all`);
  }
  if (measured === 0) {
    fail(
      `no '${LANE_JOBS.asan} ...<tab>Test #N: <name> ... Passed <secs> sec' line on stdin. Fix: ` +
        'pipe `gh run view <run-id> --log` of a run whose suites ran.',
    );
    process.exit(1);
  }
  await Bun.write(COSTS, `${JSON.stringify(table, null, 2)}\n`);
}
