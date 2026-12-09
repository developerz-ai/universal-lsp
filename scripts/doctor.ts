#!/usr/bin/env bun
/**
 * One truthful row per thing that can drift. "Present" means a real probe
 * answered, never that a file happens to exist — half of "the agent is broken"
 * is "the box is wrong", and a doctor that lies costs more than no doctor.
 *
 * `--fix` moves the stale agent worktrees that are clean and merged into a
 * quarantine directory (scripts/lib/worktrees.ts) and reports local branches
 * for manual review. A squash merge also qualifies when the exact merged PR
 * head matches and its merge commit is still reachable from origin/main.
 * `--timings` also runs the inner loops of docs/standards/dev-loop.md and judges
 * each against its budget there (scripts/lib/timings.ts).
 */
import { existsSync, statSync } from 'node:fs';
import { homedir } from 'node:os';
import { join } from 'node:path';

import { inspectBranches } from './lib/branches.ts';
import { has, run } from './lib/cmd.ts';
import { diskInventory, formatDiskBytes } from './lib/doctor-disk.ts';
import { ccacheSummary, cmakeCacheValue, newerThanDb } from './lib/doctor-probes.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import { PINNED_CLANG_TIDY, resolveClangFormat } from './lib/prereqs.ts';
import { budgetFor, budgetsFromDoc, DEV_LOOP_DOC, judge, LOOPS } from './lib/timings.ts';
import {
  githubRepoOf,
  inspectWorktrees,
  listWorktrees,
  MERGED_PRS_LIMIT,
  type MergedPr,
  mergedPrsArgv,
  removeStale,
} from './lib/worktrees.ts';
import { corpusDir } from './qa/lib/paths.ts';

interface Row {
  name: string;
  probe: () => Promise<{ good: boolean; detail: string; optional?: boolean }>;
}

const version = async (bin: string) => (await run([bin, '--version'])).stdout.split('\n')[0] ?? '';

const COMPILE_DB = 'build/dev/compile_commands.json';
const args = process.argv.slice(2);
if (args.includes('--disk')) {
  if (args.length !== 1) {
    fail('usage: bin/dev doctor --disk');
    process.exit(2);
  }
  if (!(await has('du'))) {
    fail('disk inventory needs du on PATH');
    process.exit(1);
  }
  const cacheFile = Bun.file(join(REPO_ROOT, 'build/dev/CMakeCache.txt'));
  const configuredCpm = (await cacheFile.exists())
    ? cmakeCacheValue(await cacheFile.text(), 'CPM_SOURCE_CACHE')
    : null;
  const cpm =
    configuredCpm ||
    process.env.CPM_SOURCE_CACHE ||
    join(process.env.XDG_CACHE_HOME || join(homedir(), '.cache'), 'CPM');
  const caches = [
    { name: 'CPM downloads', path: cpm.replace(/^~(?=\/|$)/, homedir()) },
    { name: 'QA corpora', path: corpusDir() },
  ];
  if (await has('ccache')) {
    const cache = await run(['ccache', '--get-config', 'cache_dir'], REPO_ROOT);
    if (cache.code === 0 && cache.stdout.trim()) {
      caches.push({ name: 'ccache', path: cache.stdout.trim() });
    }
  }

  const report = await diskInventory(REPO_ROOT, await listWorktrees(REPO_ROOT), caches);
  const { available, total } = report.capacity;
  ok(`checkout volume: ${formatDiskBytes(available)} available of ${formatDiskBytes(total)}`);
  step('Registered worktrees by generated disk usage');
  if (report.worktrees.length === 0) console.log('No generated directories found.');
  for (const tree of report.worktrees) {
    const sizes = tree.items
      .map(({ name, bytes }) => `${name} ${formatDiskBytes(bytes)}`)
      .join(', ');
    const branch = tree.branch === null ? 'detached' : JSON.stringify(tree.branch);
    const lock = tree.locked ? ', git-locked' : '';
    console.log(
      `${formatDiskBytes(tree.bytes).padStart(10)}  ${JSON.stringify(tree.path)} (${branch}${lock})  ${sizes}`,
    );
  }
  step('Shared caches');
  for (const cache of report.caches) {
    console.log(
      `${formatDiskBytes(cache.bytes).padStart(10)}  ${cache.name}  ${JSON.stringify(cache.path)}`,
    );
  }
  for (const { path, reason } of report.skipped)
    warn(`skipped ${JSON.stringify(path)} — ${reason}`);
  process.exit(0);
}

/** Merged PRs with their head commits; empty, with the reason, when gh cannot answer. */
async function mergedPrs(): Promise<{ prs: MergedPr[]; problem: string | null }> {
  if (!(await has('gh'))) return { prs: [], problem: 'gh is not installed' };
  const origin = await run(['git', 'remote', 'get-url', 'origin'], REPO_ROOT);
  const repo = origin.code === 0 ? githubRepoOf(origin.stdout) : null;
  if (!repo) return { prs: [], problem: 'origin is not a GitHub remote' };
  const res = await run(mergedPrsArgv(repo), REPO_ROOT);
  if (res.code !== 0) return { prs: [], problem: `gh pr list failed: ${res.stderr.trim()}` };
  return { prs: JSON.parse(res.stdout) as MergedPr[], problem: null };
}
const merged = await mergedPrs();
const fixing = args.includes('--fix');
const worktrees = await inspectWorktrees(REPO_ROOT, merged.prs, !fixing);
const { branches, problem: proofProblem } = await inspectBranches(REPO_ROOT, merged.prs);
const staleBranches = branches.filter((b) => b.verdict.stale);
const squashNote =
  (merged.problem ? ` (squash merges not detected: ${merged.problem} — fix: gh auth login)` : '') +
  (merged.prs.length >= MERGED_PRS_LIMIT
    ? ` (squash-merge lookup limited to ${MERGED_PRS_LIMIT} PRs; older PRs may be missing)`
    : '') +
  (proofProblem ? ` (${proofProblem})` : '');
const staleWorktrees = worktrees.filter((w) => w.verdict.stale);

const ROWS: Row[] = [
  {
    name: 'cmake',
    probe: async () => {
      if (!(await has('cmake'))) return { good: false, detail: 'missing — run bin/setup' };
      const v = (await version('cmake')).match(/(\d+)\.(\d+)/);
      const major = Number(v?.[1] ?? 0);
      const minor = Number(v?.[2] ?? 0);
      const good = major > 3 || (major === 3 && minor >= 24);
      return {
        good,
        detail: good ? `${major}.${minor}` : `${major}.${minor} — presets need ≥ 3.24`,
      };
    },
  },
  {
    name: 'compiler',
    probe: async () => {
      const cxx = (await has('g++')) ? 'g++' : (await has('clang++')) ? 'clang++' : '';
      if (!cxx) return { good: false, detail: 'no C++ compiler on PATH' };
      return { good: true, detail: await version(cxx) };
    },
  },
  {
    name: 'clang-format',
    probe: async () => {
      const { bin, rejected } = await resolveClangFormat(process.env.CLANG_FORMAT, { has, run });
      return bin
        ? { good: true, detail: `${bin}: ${await version(bin)}` }
        : { good: false, detail: `the format gate cannot run — ${rejected.join('; ')}` };
    },
  },
  {
    name: 'clang-tidy',
    probe: async () =>
      (await has(PINNED_CLANG_TIDY))
        ? { good: true, detail: `${PINNED_CLANG_TIDY}: ${await version(PINNED_CLANG_TIDY)}` }
        : {
            good: false,
            optional: true,
            detail: `${PINNED_CLANG_TIDY} missing — CI still runs it; local static analysis is off`,
          },
  },
  {
    name: 'ccache',
    probe: async () => {
      if (!(await has('ccache'))) {
        return { good: false, optional: true, detail: 'missing — rebuilds recompile from scratch' };
      }
      const summary = ccacheSummary((await run(['ccache', '--print-stats'])).stdout);
      return {
        good: true,
        detail: `${await version('ccache')} — ${summary ?? 'no statistics (ccache older than 4.0)'}`,
      };
    },
  },
  {
    // What cmake/BuildSpeed.cmake settled on for build/dev — not what is on PATH.
    name: 'linker',
    probe: async () => {
      const cache = Bun.file(`${REPO_ROOT}/build/dev/CMakeCache.txt`);
      const linker = (await cache.exists())
        ? cmakeCacheValue(await cache.text(), 'ULSP_LINKER')
        : null;
      if (linker === null) {
        return { good: false, optional: true, detail: 'unknown — run cmake --preset dev' };
      }
      return linker === 'default'
        ? {
            good: false,
            optional: true,
            detail: 'default ld (bfd) — install mold, then cmake --preset dev, for faster links',
          }
        : {
            good: true,
            detail:
              linker === 'caller'
                ? "set by the configure's own link flags (-fuse-ld), left alone"
                : `${linker} — build/dev links with it`,
          };
    },
  },
  {
    name: 'clang++',
    probe: async () =>
      (await has('clang++'))
        ? { good: true, detail: await version('clang++') }
        : { good: false, optional: true, detail: 'missing — the fuzz preset cannot configure' },
  },
  {
    name: 'build tree',
    probe: async () =>
      existsSync(`${REPO_ROOT}/build/dev/CMakeCache.txt`)
        ? { good: true, detail: 'build/dev configured' }
        : { good: false, detail: 'not configured — run bin/setup' },
  },
  {
    // .clangd points clangd here. Stale or absent, it reports false "file not found".
    name: 'clangd compile db',
    probe: async () => {
      if (!existsSync(`${REPO_ROOT}/${COMPILE_DB}`)) {
        return { good: false, optional: true, detail: `no ${COMPILE_DB} — run bin/setup` };
      }
      const inputs = (await trackedFiles(['*CMakeLists.txt', 'cmake/*', 'CMakePresets.json']))
        .filter((path) => existsSync(`${REPO_ROOT}/${path}`))
        .map((path) => ({ path, mtimeMs: statSync(`${REPO_ROOT}/${path}`).mtimeMs }));
      const newer = newerThanDb(statSync(`${REPO_ROOT}/${COMPILE_DB}`).mtimeMs, inputs);
      return newer
        ? {
            good: false,
            optional: true,
            detail: `stale — ${newer.path} changed after it was written. Run: cmake --preset dev`,
          }
        : { good: true, detail: `${COMPILE_DB} present and fresh` };
    },
  },
  {
    name: 'tests registered',
    probe: async () => {
      const res = await run(['ctest', '--preset', 'dev', '-N'], REPO_ROOT);
      const count = (res.stdout.match(/^\s*Test\s+#\d+/gm) ?? []).length;
      return count > 0
        ? { good: true, detail: `${count} test(s) discovered` }
        : { good: false, detail: 'ctest discovered 0 tests — build first: bin/dev build' };
    },
  },
  {
    name: 'worktrees',
    probe: async () => {
      const count = `${worktrees.length} under .claude/worktrees`;
      if (staleWorktrees.length === 0)
        return { good: true, detail: `${count}, none stale${squashNote}` };
      const list = staleWorktrees
        .map(
          ({ worktree, verdict }) => `\n      ${worktree.path} — ${verdict.stale && verdict.why}`,
        )
        .join('');
      return {
        good: false,
        optional: true,
        detail: `${count}, ${staleWorktrees.length} stale — bin/dev doctor --fix${squashNote}${list}`,
      };
    },
  },
  {
    name: 'branches',
    probe: async () => {
      const count = `${branches.length} local`;
      if (staleBranches.length === 0)
        return { good: true, detail: `${count}, none stale${squashNote}` };
      const list = staleBranches
        .map(({ branch, verdict }) => `\n      ${branch.name} — ${verdict.stale && verdict.why}`)
        .join('');
      return {
        good: false,
        optional: true,
        detail: `${count}, ${staleBranches.length} stale — review branches manually${squashNote}${list}`,
      };
    },
  },
];

let bad = 0;
for (const row of ROWS) {
  const { good, detail, optional } = await row.probe();
  if (good) ok(`${row.name.padEnd(18)} ${detail}`);
  else if (optional) warn(`${row.name.padEnd(18)} ${detail}`);
  else {
    fail(`${row.name.padEnd(18)} ${detail}`);
    bad++;
  }
}

if (fixing) {
  step(`Quarantining stale worktrees (${staleWorktrees.length})`);
  for (const r of await removeStale(REPO_ROOT, staleWorktrees, merged.prs)) {
    if (r.removed) ok(`moved   ${r.path} — ${r.note}`);
    else if (r.failed) {
      fail(`${r.path} — ${r.note}`);
      bad++;
    } else warn(`kept    ${r.path} — ${r.note}`);
  }
}

if (args.includes('--timings')) {
  step('Timing the inner loops against docs/standards/dev-loop.md §Speed budgets');
  const table = budgetsFromDoc(await Bun.file(`${REPO_ROOT}/${DEV_LOOP_DOC}`).text());
  for (const b of LOOPS) {
    const budgetS = budgetFor(table, b.loop);
    const started = performance.now();
    let failed = '';
    for (const argv of b.argv) {
      const res = await run(argv, REPO_ROOT);
      if (res.code !== 0) {
        failed = `\`${argv.join(' ')}\` exited ${res.code}: ${res.stderr.trim().slice(-300)}`;
        break;
      }
    }
    const { good, detail } = failed
      ? { good: false, detail: failed }
      : judge(performance.now() - started, budgetS);
    if (good) ok(`${b.loop.padEnd(44)} ${detail}`);
    else {
      fail(`${b.loop.padEnd(44)} ${detail}`);
      bad++;
    }
  }
}

process.exit(bad === 0 ? 0 : 1);
