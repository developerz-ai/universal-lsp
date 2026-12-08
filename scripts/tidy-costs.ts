#!/usr/bin/env bun
/**
 * Refresh the per-file clang-tidy costs the CI shards are balanced by.
 *
 *   (gh run view <run-id> --log; gh run view <other-run-id> --log) | bun run scripts/tidy-costs.ts
 *
 * Feed it the logs of runs that linted everything (a push to main runs `--all`
 * across every shard). Two or more: a file's cost is its mean across them, and
 * a single run's timings swing with the runner each shard landed on. Writes scripts/lib/tidy-costs.json, sorted by path. Run
 * it when the shards' clang-tidy steps drift more than a minute or two apart.
 */
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { parseTidyLog } from './lib/tidy-scope.ts';

const costs = parseTidyLog(await Bun.stdin.text());
const files = Object.keys(costs).sort();
if (files.length === 0) {
  fail('no `✔ <file> <secs>s` lines on stdin. Fix: pipe the log of a full clang-tidy run.');
  process.exit(1);
}
const out = Object.fromEntries(files.map((file) => [file, costs[file]]));
await Bun.write(`${REPO_ROOT}/scripts/lib/tidy-costs.json`, `${JSON.stringify(out, null, 2)}\n`);
const total = files.reduce((sum, file) => sum + (costs[file] as number), 0);
ok(`scripts/lib/tidy-costs.json: ${files.length} file(s), ${total.toFixed(0)} s in all`);
