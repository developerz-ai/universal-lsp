#!/usr/bin/env bun
/**
 * Refresh the per-file clang-tidy costs the CI shards are balanced by.
 *
 *   (gh run view <run-id> --log; gh run view <other-run-id> --log) | bun run scripts/tidy-costs.ts
 *
 * Feed it the logs of runs with many clang-tidy shards, of a pull request that
 * changed much: no run lints everything, so a file they do not have keeps its
 * cost. Two or more: a file's cost is its mean across them, and a single run's
 * timings swing with the runner each shard landed on. Writes
 * scripts/lib/tidy-costs.json, sorted by path. Run it when the shards'
 * clang-tidy steps drift more than a minute or two apart.
 */
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { lintSources, parseTidyCosts, parseTidyLog, refreshedCosts } from './lib/tidy-scope.ts';

const TABLE = 'scripts/lib/tidy-costs.json';
const seen = parseTidyLog(await Bun.stdin.text());
const measured = Object.keys(seen).length;
if (measured === 0) {
  fail('no `✔ <file> <secs>s` lines on stdin. Fix: pipe the log of a run with clang-tidy shards.');
  process.exit(1);
}
const table = Bun.file(`${REPO_ROOT}/${TABLE}`);
const known = parseTidyCosts(await table.json(), TABLE);
const costs = refreshedCosts(known, seen, lintSources(await trackedFiles()));
await Bun.write(table, `${JSON.stringify(costs, null, 2)}\n`);
const all = Object.values(costs);
const total = all.reduce((sum, secs) => sum + secs, 0);
ok(`${TABLE}: ${all.length} file(s), ${total.toFixed(0)} s in all; ${measured} in the logs`);
