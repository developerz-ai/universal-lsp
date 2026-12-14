#!/usr/bin/env bun
/**
 * Refresh the per-suite ASan test costs the CI shards are balanced by.
 *
 *   gh run view <run-id> --log | bun run scripts/asan-costs.ts
 *
 * Feed it the log of a run whose ASan shards all ran (any green CI run). Two or
 * more runs: a test's cost is its mean across them. Writes
 * scripts/lib/asan-costs.json, sorted by target. Run it when the ASan shards'
 * Test steps drift more than a minute apart: the costs only balance the shards,
 * a suite missing from them still runs (scripts/lib/asan-shards.ts).
 */
import { parseCtestLog } from './lib/asan-shards.ts';
import { cli } from './lib/cli.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';

/** How ci.yml names the `sanitizers` job's cells (scripts/ci-shards.test.ts). */
const ASAN_JOB = 'ASan + UBSan (';

cli({
  usage: 'gh run view <run-id> --log | bun run scripts/asan-costs.ts',
  about: 'Rewrite scripts/lib/asan-costs.json from the ctest lines of a CI log on stdin.',
});

// `gh run view --log` starts every line with its job's name; the dev cells' ctest
// lines are in there too, at a third of the cost.
const asan = (await Bun.stdin.text()).split('\n').filter((line) => line.startsWith(ASAN_JOB));
const costs = parseCtestLog(asan.join('\n'));
const targets = Object.keys(costs).sort();
if (targets.length === 0) {
  fail(
    `no '${ASAN_JOB} ...<tab>Test #N: <name> ... Passed <secs> sec' line on stdin. Fix: pipe ` +
      '`gh run view <run-id> --log` of a run whose ASan shards ran.',
  );
  process.exit(1);
}
const out = Object.fromEntries(targets.map((target) => [target, costs[target]]));
await Bun.write(`${REPO_ROOT}/scripts/lib/asan-costs.json`, `${JSON.stringify(out, null, 2)}\n`);
const total = targets.reduce((sum, target) => sum + (costs[target] as number), 0);
ok(`scripts/lib/asan-costs.json: ${targets.length} suite(s), ${total.toFixed(0)} s in all`);
