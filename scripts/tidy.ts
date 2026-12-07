#!/usr/bin/env bun
/**
 * clang-tidy, in parallel, over the files a change can reach.
 *
 *   bun run scripts/tidy.ts --changed [-j N] [-- <clang-tidy args>]
 *   bun run scripts/tidy.ts --all     [-j N] [-- <clang-tidy args>]
 *
 * `--changed` diffs against $BASE_REF (default origin/main) and lints what
 * scripts/lib/tidy-scope.ts selects; it widens to everything by itself when the
 * change could reach anything. `--all` is what CI runs outside a pull request.
 *
 * One clang-tidy process per file, `-j` at a time (default: every core). The
 * tool has no parallel mode of its own, and run-clang-tidy only visits files
 * that are in the compile database — headers are not, and they are linted here.
 *
 * Needs build/dev configured and its generated sources built; `bin/dev tidy`
 * does both first.
 */
import { existsSync } from 'node:fs';
import { availableParallelism } from 'node:os';

import { run } from './lib/cmd.ts';
import { changedFiles, REPO_ROOT } from './lib/git.ts';
import { dim, fail, ok, step } from './lib/log.ts';
import { runPool } from './lib/pool.ts';
import {
  isScanned,
  lintSources,
  parseIncludes,
  TIDY_BUILD_DIR,
  tidyArgv,
  tidyScope,
} from './lib/tidy-scope.ts';

const USAGE = 'usage: bun run scripts/tidy.ts (--changed | --all) [-j N] [-- <clang-tidy args>]';
const usage = (problem: string): never => {
  fail(`${problem}\n${USAGE}`);
  process.exit(2);
};

const argv = process.argv.slice(2);
const split = argv.indexOf('--');
const own = split === -1 ? argv : argv.slice(0, split);
const extra = split === -1 ? [] : argv.slice(split + 1);

let mode: '--changed' | '--all' | undefined;
let jobs = availableParallelism();
for (let i = 0; i < own.length; i += 1) {
  const arg = own[i] as string;
  if (arg === '--changed' || arg === '--all') {
    if (mode !== undefined && mode !== arg) usage('--changed and --all are exclusive');
    mode = arg;
  } else if (arg === '-j') {
    i += 1;
    jobs = Number(own[i]);
    if (!Number.isInteger(jobs) || jobs < 1) usage(`-j needs a positive integer, got '${own[i]}'`);
  } else {
    usage(`unknown argument '${arg}'`);
  }
}
if (mode === undefined) usage('say which files: --changed or --all');

const database = `${TIDY_BUILD_DIR}/compile_commands.json`;
if (!existsSync(`${REPO_ROOT}/${database}`)) {
  fail(
    `${database} is missing, so clang-tidy has no compile flags to parse with.\n` +
      `Fix: bin/dev tidy, or: cmake --preset dev && cmake --build ${TIDY_BUILD_DIR} --target ulsp_generated`,
  );
  process.exit(1);
}

// Tracked AND untracked: a file an agent has just written is not in the index yet.
const listed = await run(
  ['git', 'ls-files', '--cached', '--others', '--exclude-standard'],
  REPO_ROOT,
);
if (listed.code !== 0) {
  fail(`git ls-files exited ${listed.code}: ${listed.stderr.trim()}`);
  process.exit(1);
}
const scanned = listed.stdout
  .split('\n')
  .filter((path) => isScanned(path) && existsSync(`${REPO_ROOT}/${path}`));

if (lintSources(scanned).length === 0) {
  // Not a pass: every subsystem has sources, so zero means the listing is wrong.
  fail('no C++ sources found to lint — the check verified nothing. Fix the file listing.');
  process.exit(1);
}

let files = lintSources(scanned);
let reason = 'every source (--all)';
if (mode === '--changed') {
  const includes: Record<string, string[]> = {};
  for (const path of scanned) {
    includes[path] = parseIncludes(await Bun.file(`${REPO_ROOT}/${path}`).text());
  }
  const changed = await changedFiles(process.env.BASE_REF || 'origin/main');
  const scope = tidyScope({ changed, includes });
  files = scope.files;
  reason = scope.full ? `every source — ${scope.reason}` : scope.reason;
}

step(`clang-tidy: ${files.length} file(s), -j${jobs} ${dim(reason)}`);
if (files.length === 0) {
  ok('nothing to lint: the change reaches no linted source');
  process.exit(0);
}

const started = Date.now();
const results = await runPool(files, jobs, async (file) => {
  const at = Date.now();
  const result = await run(tidyArgv(file, extra), REPO_ROOT);
  const secs = dim(`${((Date.now() - at) / 1000).toFixed(1)}s`);
  // Printed whole, as each file finishes: interleaved output from N processes
  // cannot be read, and a warning on a passing file is still worth seeing.
  if (result.code === 0) {
    ok(`${file} ${secs}`);
    if (result.stdout.trim()) console.log(result.stdout.trimEnd());
  } else {
    fail(`${file} ${secs}`);
    console.error(result.stdout.trimEnd());
    console.error(result.stderr.trimEnd());
  }
  return { file, code: result.code };
});

const failed = results.filter((r) => r.code !== 0).map((r) => r.file);
const total = dim(`${((Date.now() - started) / 1000).toFixed(1)}s`);
if (failed.length > 0) {
  fail(`clang-tidy failed on ${failed.length} of ${files.length} file(s) ${total}`);
  console.error(failed.map((f) => `  ${tidyArgv(f, extra).join(' ')}`).join('\n'));
  process.exit(1);
}
ok(`clang-tidy clean: ${files.length} file(s) ${total}`);
