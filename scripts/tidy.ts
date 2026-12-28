#!/usr/bin/env bun
/**
 * clang-tidy, in parallel, over the files a change can reach.
 *
 *   bun run scripts/tidy.ts [--changed] [-j N] [-- <clang-tidy args>]
 *   bun run scripts/tidy.ts --all       [-j N] [-- <clang-tidy args>]
 *   bun run scripts/tidy.ts --files <paths> [-j N] [-- <clang-tidy args>]
 *   bun run scripts/tidy.ts [--changed | --all] --plan
 *   bun run scripts/tidy.ts [--changed | --all] --shard I/N
 *
 * `--changed` (the default) diffs against $BASE_REF (default origin/main) and
 * lints what scripts/lib/tidy-scope.ts selects; it widens to everything by
 * itself when the change could reach anything. `--all` is what CI runs outside
 * a pull request. `--files` lints those, also in a worktree that never built: with
 * the flags of one that did (scripts/lib/dev-database.ts).
 *
 * `--plan` lints nothing: it prints the selection and writes `tidy_shards`, the
 * job matrix CI splits it across, to $GITHUB_OUTPUT, with `tidy_stale`, the files
 * it expects no cached verdict for. `--shard I/N` then lints one slice in each job,
 * given that list as $TIDY_STALE. Both compute the same selection and balance it by
 * the measured per-file costs in scripts/lib/tidy-costs.json, so the shards cover it
 * exactly once and finish close together.
 *
 * `--enforced` leaves out the checks whose findings are only warnings: the verdict CI
 * needs, for a third less time.
 *
 * One clang-tidy process per file, `-j` at a time (default: sized from the
 * memory budget). The tool has no parallel mode of its own, and run-clang-tidy only visits files
 * that are in the compile database — headers are not, and they are linted here.
 *
 * A file whose every input is byte-identical to a clean run's is not linted
 * again: its result is replayed from build/dev/tidy-cache
 * (scripts/lib/tidy-cache.ts). CI restores that cache from the last push to
 * main, so a pull request lints what it changed, not what it can reach.
 *
 * Needs build/dev configured and its generated sources built, here or, for `--files`,
 * in another checkout; `bin/dev tidy` does both first, but for `--files`.
 */
import { appendFileSync, existsSync, mkdirSync } from 'node:fs';
import { relative } from 'node:path';

import { usageExit, wantsHelp } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import type { CompileCommand } from './lib/compile-commands.ts';
import { DEV_DATABASE, DevDatabaseError, devDatabase } from './lib/dev-database.ts';
import { fileChangedAt, standingAbove, startAfter } from './lib/file-changed.ts';
import { changedFiles, REPO_ROOT, workingTreeFiles } from './lib/git.ts';
import { dim, fail, ok, step, warn } from './lib/log.ts';
import { planWorkers } from './lib/mem-budget.ts';
import { runPool } from './lib/pool.ts';
import { PINNED_CLANG_TIDY } from './lib/prereqs.ts';
import { repoPaths } from './lib/repo-paths.ts';
import {
  cacheConfig,
  compileDirectory,
  compileFlags,
  entriesInTree,
  fileHasher,
  INCLUDE_TRACE_ARGS,
  includeDirs,
  likelyStale,
  RULE_FILES,
  splitIncludeTrace,
  TIDY_CACHE_DIR,
  TIDY_SHARD_EXPORT_DIR,
  TidyCache,
  treeLinks,
  treeRules,
} from './lib/tidy-cache.ts';
import { writeTidyDatabase } from './lib/tidy-db.ts';
import { gccArgs, TidyGccError } from './lib/tidy-gcc.ts';
import {
  enforcedChecks,
  lintSources,
  parseTidyArgs,
  parseTidyCosts,
  planShards,
  reachOf,
  runCosts,
  shardFiles,
  TIDY_BUILD_DIR,
  TIDY_DB_DIR,
  type TidyArgs,
  TidyUsageError,
  tidyArgv,
  tidyScope,
} from './lib/tidy-scope.ts';

const USAGE =
  'bin/dev tidy [--changed | --all | --files <paths>] [-j N] [--plan | --shard I/N] [--enforced] [-- <clang-tidy args>]';
if (wantsHelp(process.argv.slice(2))) {
  console.log(
    `usage: ${USAGE}\n\nclang-tidy over what the change reaches (default), or --all.\n--files  those, without a build: a worktree that has none takes the flags of one that has\n--enforced  only the checks that can fail the run, as CI does: a third less time`,
  );
  process.exit(0);
}
let args: TidyArgs;
try {
  args = parseTidyArgs(process.argv.slice(2), planWorkers().aux);
} catch (error) {
  if (!(error instanceof TidyUsageError)) throw error;
  usageExit(error.message, USAGE);
}
const { mode, jobs, shard, plan, enforced, extra } = args;
const checks = enforced ? [enforcedChecks(await Bun.file(`${REPO_ROOT}/.clang-tidy`).text())] : [];

let commands: CompileCommand[] = [];
if (!plan) {
  try {
    const { commands: found, from } = await devDatabase(REPO_ROOT);
    // What the change reaches is judged by its own build, and only what is named by another's.
    if (from !== REPO_ROOT && mode !== '--files')
      throw new DevDatabaseError(
        `${DEV_DATABASE} is missing, so clang-tidy has no compile flags to parse with. ` +
          `Fix: bin/dev tidy, or: cmake --preset dev && cmake --build ${TIDY_BUILD_DIR} --target ulsp_generated`,
      );
    commands = found;
    if (from !== REPO_ROOT) step(`with the flags of ${relative(REPO_ROOT, from)}/build/dev`);
  } catch (error) {
    if (!(error instanceof DevDatabaseError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
// Tracked AND untracked: a file an agent has just written is not in the index yet.
const tree = (await workingTreeFiles()).filter((path) => existsSync(`${REPO_ROOT}/${path}`));
const all = lintSources(tree);

// What clang-tidy reads: the build's flags without precompiled headers, and an entry for each
// linted header. Written before the run begins, like the cache directory below.
const database = `${TIDY_DB_DIR}/compile_commands.json`;
if (!plan) await writeTidyDatabase(commands, `${REPO_ROOT}/${TIDY_DB_DIR}`, REPO_ROOT, all);
// Made before the run begins: creating it moves its parent's change time, and a
// header under that parent would then never be cached.
if (!plan && extra.length === 0) mkdirSync(`${REPO_ROOT}/${TIDY_CACHE_DIR}`, { recursive: true });
// Before anything is read: an input changed after this is not cached (tidy-cache.ts).
const began = plan ? Date.now() : await startAfter(`${REPO_ROOT}/${database}`);

const planted = entriesInTree(tree);
if (planted.length > 0) {
  fail(
    `${planted.join(', ')}: clang-tidy cache entries are in the tree, so a commit could ` +
      `supply a clean verdict no clang-tidy run produced.\nFix: git rm --cached ${planted.join(' ')}`,
  );
  process.exit(1);
}

if (all.length === 0) {
  // Not a pass: every subsystem has sources, so zero means the listing is wrong.
  fail('no C++ sources found to lint — the check verified nothing. Fix the file listing.');
  process.exit(1);
}

let files = all;
let reason = 'every source (--all)';
const changed =
  plan || mode === '--changed' ? await changedFiles(process.env.BASE_REF || 'origin/main') : [];
const scope = tidyScope({ changed, files: all });
if (mode === '--changed') {
  files = scope.files;
  reason = scope.full ? `every source — ${scope.reason}` : scope.reason;
}
if (args.files !== undefined) {
  // bin/dev goes to the checkout's root; BIN_DEV_CWD is where it was typed.
  const named = repoPaths(args.files, REPO_ROOT, process.env.BIN_DEV_CWD ?? REPO_ROOT);
  const gone = named.find((file) => !existsSync(`${REPO_ROOT}/${file}`));
  if (gone !== undefined) usageExit(`${gone} is not there`, USAGE);
  files = all.filter((file) => named.includes(file));
  reason = 'by name (--files)';
  const others = named.filter((file) => !files.includes(file));
  if (others.length > 0)
    warn(`not linted, as no test, vendored file or graph-lite fragment is: ${others.join(' ')}`);
}

// Plan and shards read the same table from the same checkout, so they split alike.
const COSTS = 'scripts/lib/tidy-costs.json';
const costs = parseTidyCosts(await Bun.file(`${REPO_ROOT}/${COSTS}`).json(), COSTS);

const ruleFiles: Record<string, string> = {};
for (const path of tree.filter((p) => RULE_FILES.test(p)))
  ruleFiles[path] = await Bun.file(`${REPO_ROOT}/${path}`).text();
// Set on a GitHub runner alone, where the plan and the lint are two machines.
const { ImageOS = '', ImageVersion = '' } = process.env;
const rules = treeRules(ruleFiles, `${ImageOS}-${ImageVersion}`);

if (plan) {
  // Whatever the change can reach: its own last run may have linted that already.
  const cached = `${REPO_ROOT}/${TIDY_CACHE_DIR}`;
  const stale = await likelyStale(cached, REPO_ROOT, files, fileHasher(), rules);
  const reach = reachOf(stale);
  // `detect` knows what else the run starts (scripts/changed.ts).
  const name = reach === 'wide' ? 'TIDY_MOST' : 'TIDY_MOST_NARROW';
  const most = Number(process.env[name] ?? 8);
  // An empty one is 0: no shard, and a green check over files nobody linted.
  if (!Number.isInteger(most) || most < 1) {
    fail(
      `${name}='${process.env[name]}' is no number of jobs. Fix: tidy_most in scripts/changed.ts`,
    );
    process.exit(1);
  }
  const shards = planShards(files, runCosts(files, costs, stale), most);
  step(
    `clang-tidy plan: ${files.length} file(s), ${stale.length} to lint, ` +
      `${shards.length} shard(s) ${dim(reason)}`,
  );
  // APPEND — $GITHUB_OUTPUT accumulates across every step in the job.
  if (process.env.GITHUB_OUTPUT) {
    appendFileSync(
      process.env.GITHUB_OUTPUT,
      `tidy_shards=${JSON.stringify(shards)}\ntidy_stale=${JSON.stringify(stale)}\n` +
        `reach=${reach}\n`,
    );
  }
  process.exit(0);
}
if (shard !== undefined) {
  // The plan's own list: a shard that worked it out again could split another way, and then
  // a file would be in no shard.
  const stale = (JSON.parse(process.env.TIDY_STALE || 'null') as string[] | null) ?? undefined;
  files = shardFiles(files, shard, runCosts(files, costs, stale));
  reason = `shard ${shard.index}/${shard.count} of ${reason}`;
}

step(`clang-tidy: ${files.length} file(s), -j${jobs} ${dim(reason)}`);
if (files.length === 0) {
  ok('nothing to lint: the change reaches no linted source');
  process.exit(0);
}

let gcc: string[];
try {
  // Told to read libc++, it reads no GCC's library.
  gcc = extra.some((arg) => arg.endsWith('-stdlib=libc++')) ? [] : await gccArgs();
} catch (error) {
  if (!(error instanceof TidyGccError)) throw error;
  fail(error.message);
  process.exit(1);
}
if (gcc.length > 0) console.log(dim(`reading the C++ library with ${gcc.join(' ')}`));

// Clean results of files whose every input is unchanged (scripts/lib/tidy-cache.ts).
// Extra arguments can name files the key cannot see (a --config-file, a plugin):
// such a run neither reads nor writes the cache.
let cache: TidyCache | undefined;
let linksAtStart = '';
if (extra.length === 0) {
  const version = await run([PINNED_CLANG_TIDY, '--version']);
  if (version.code !== 0) {
    fail(`${PINNED_CLANG_TIDY} --version exited ${version.code}: ${version.stderr.trim()}`);
    process.exit(1);
  }
  const configFiles: Record<string, string> = {};
  for (const path of tree.filter((p) => /(?:^|\/)\.clang-(?:tidy|format)$/.test(p))) {
    configFiles[path] = await Bun.file(`${REPO_ROOT}/${path}`).text();
  }
  linksAtStart = await treeLinks(REPO_ROOT, tree);
  const written = await Bun.file(`${REPO_ROOT}/${database}`).json();
  const standing = await standingAbove([REPO_ROOT, ...includeDirs(written)]);
  cache = new TidyCache({
    dir: `${REPO_ROOT}/${TIDY_CACHE_DIR}`,
    root: REPO_ROOT,
    config: cacheConfig([version.stdout, ...gcc, ...checks].join('\n'), configFiles, linksAtStart),
    rules,
    flags: compileFlags(written, database),
    directory: compileDirectory(written),
    hash: fileHasher(),
    tree,
    since: began,
    changedAt: (path) => fileChangedAt(path, undefined, standing),
    // Read once above, read again by every clang-tidy process: an edit to one
    // mid-run would store a verdict under a key it was not produced with.
    inputs: [database, ...Object.keys(configFiles)].map((path) => `${REPO_ROOT}/${path}`),
  });
} else {
  step(`extra clang-tidy arguments: every file is linted, nothing is cached`);
}

interface Linted {
  file: string;
  code: number;
  cached: boolean;
  stored?: boolean;
}

/** One file: replayed when the cache may, else linted (and stored when clean). */
async function lint(file: string, useCache: boolean): Promise<Linted> {
  const cached = useCache ? await cache?.lookup(file) : undefined;
  if (cached !== undefined) {
    // No seconds on this line: scripts/tidy-costs.ts reads costs from those.
    ok(`${file} ${dim('(cached)')}`);
    if (cached.stdout.trim()) console.log(cached.stdout.trimEnd());
    return { file, code: 0, cached: true };
  }
  const at = Date.now();
  // The include trace goes before `extra`: after a `--` there, it would be a compiler flag.
  const result = await run(
    tidyArgv(file, [...INCLUDE_TRACE_ARGS, ...gcc, ...checks, ...extra]),
    REPO_ROOT,
  );
  const { headers, rest: stderr } = splitIncludeTrace(result.stderr);
  const secs = dim(`${((Date.now() - at) / 1000).toFixed(1)}s`);
  // Printed whole, as each file finishes: interleaved output from N processes
  // cannot be read, and a warning on a passing file is still worth seeing.
  if (result.code === 0) {
    ok(`${file} ${secs}`);
    if (result.stdout.trim()) console.log(result.stdout.trimEnd());
    const stored = useCache
      ? ((await cache?.store(file, headers, { stdout: result.stdout, stderr })) ?? false)
      : false;
    return { file, code: result.code, cached: false, stored };
  }
  fail(`${file} ${secs}`);
  console.error(result.stdout.trimEnd());
  console.error(stderr.trimEnd());
  return { file, code: result.code, cached: false };
}

const started = Date.now();
const results = await runPool(files, jobs, (file) => lint(file, true));
// A replayed verdict whose inputs moved during the run (an edit after their
// digests were memoised) describes bytes no longer on disk: lint those again,
// uncached, and let that verdict stand.
// Did the tree's file list or links move during the run? An include search may
// then find another header than any recorded digest describes.
let treeMoved = false;
if (cache !== undefined) {
  const treeNow = (await workingTreeFiles()).filter((path) => existsSync(`${REPO_ROOT}/${path}`));
  treeMoved =
    treeNow.join('\n') !== tree.join('\n') ||
    (await treeLinks(REPO_ROOT, treeNow)) !== linksAtStart;
}
const stale = new Set((await cache?.staleHits(treeMoved)) ?? []);
if (stale.size > 0) {
  const moved = treeMoved ? "the tree's files or links" : cache?.moved.slice(0, 3).join(', ');
  step(`${stale.size} replayed file(s) linted again: ${moved} changed during the run`);
  const again = await runPool([...stale], jobs, (file) => lint(file, false));
  for (const redo of again) results[results.findIndex((r) => r.file === redo.file)] = redo;
}
// A shard hands on only its own entries, in their own directory: CI merges
// every shard's into one cache. The cache itself stays whole.
if (shard !== undefined && cache !== undefined) {
  const out = `${REPO_ROOT}/${TIDY_SHARD_EXPORT_DIR}`;
  step(`${await cache.exportTo(files, out)} cache entries exported to ${TIDY_SHARD_EXPORT_DIR}`);
}

const failed = results.filter((r) => r.code !== 0).map((r) => r.file);
const total = dim(`${((Date.now() - started) / 1000).toFixed(1)}s`);
if (failed.length > 0) {
  fail(`clang-tidy failed on ${failed.length} of ${files.length} file(s) ${total}`);
  console.error(
    failed.map((f) => `  ${tidyArgv(f, [...gcc, ...checks, ...extra]).join(' ')}`).join('\n'),
  );
  process.exit(1);
}
const hits = results.filter((r) => r.cached).length;
// A clean miss that was not stored had an input change during the run.
const stored = results.filter((r) => 'stored' in r && r.stored).length;
ok(
  `clang-tidy clean: ${files.length} file(s), ${hits} unchanged since a clean run, ` +
    `${stored} newly cached ${total}`,
);
