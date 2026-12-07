#!/usr/bin/env bun
/**
 * One truthful row per thing that can drift. "Present" means a real probe
 * answered, never that a file happens to exist — half of "the agent is broken"
 * is "the box is wrong", and a doctor that lies costs more than no doctor.
 *
 * `--fix` moves the stale agent worktrees that are clean and merged into a
 * quarantine directory (scripts/lib/worktrees.ts) and says why it left the others.
 */
import { existsSync, statSync } from 'node:fs';

import { has, run } from './lib/cmd.ts';
import { ccacheSummary, cmakeCacheValue, newerThanDb } from './lib/doctor-probes.ts';
import { REPO_ROOT, trackedFiles } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import { PINNED_CLANG_TIDY, resolveClangFormat } from './lib/prereqs.ts';
import { inspectWorktrees, removeStale } from './lib/worktrees.ts';

interface Row {
  name: string;
  probe: () => Promise<{ good: boolean; detail: string; optional?: boolean }>;
}

const version = async (bin: string) => (await run([bin, '--version'])).stdout.split('\n')[0] ?? '';

const COMPILE_DB = 'build/dev/compile_commands.json';
const worktrees = await inspectWorktrees(REPO_ROOT);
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
      if (staleWorktrees.length === 0) return { good: true, detail: `${count}, none stale` };
      const list = staleWorktrees
        .map(
          ({ worktree, verdict }) => `\n      ${worktree.path} — ${verdict.stale && verdict.why}`,
        )
        .join('');
      return {
        good: false,
        optional: true,
        detail: `${count}, ${staleWorktrees.length} stale — bin/dev doctor --fix${list}`,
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

if (process.argv.includes('--fix')) {
  step(`Quarantining stale worktrees (${staleWorktrees.length})`);
  for (const r of await removeStale(REPO_ROOT, staleWorktrees)) {
    if (r.removed) ok(`moved   ${r.path} — ${r.note}`);
    else if (r.failed) {
      fail(`${r.path} — ${r.note}`);
      bad++;
    } else warn(`kept    ${r.path} — ${r.note}`);
  }
}

process.exit(bad === 0 ? 0 : 1);
