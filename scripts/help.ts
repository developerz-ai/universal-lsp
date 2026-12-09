#!/usr/bin/env bun
/**
 * The script catalog. CLAUDE.md points here rather than listing every command;
 * help.test.ts fails when a bin/ command is missing from it.
 */
import { COMMANDS as QA } from './qa/main.ts';

export const CATALOG: Array<[string, string]> = [
  ['bin/setup', 'prerequisites → configure build/dev (clangd reads its compile database)'],
  [
    'bin/dev build [preset]',
    'build (dev | dev-lite | asan | tsan | fuzz | trace | bench | release)',
  ],
  ['bin/dev test [regex]', 'run the suite, or the tests matching regex'],
  ['bin/dev asan', 'configure + build + test under ASan/UBSan'],
  ['bin/dev tsan [regex]', 'configure + build + test under ThreadSanitizer'],
  ['bin/dev bench [args]', 'build the bench preset, run graph_lite_bench with args'],
  ['bin/dev golden', 'regenerate golden files (ULSP_UPDATE_GOLDEN=1); review the diff'],
  ['bin/dev run <target>', 'build + run one binary'],
  [
    'bin/dev tidy [--changed|--all]',
    'parallel clang-tidy: what the change reaches (default), or everything',
  ],
  [
    'bin/dev build-times [N] [preset]',
    'the N slowest compiles in build/<preset> (default 15, dev)',
  ],
  ['bin/dev build-times [N] --trace', 'clang -ftime-trace rebuild: which headers cost the most'],
  ['bin/dev clean [preset|--all]', 'delete build/<preset> (default dev), or all of build/'],
  [
    'bin/dev deps [--offline-check]',
    'prefetch pinned deps into the CPM cache / prove it is enough',
  ],
  ['bin/dev fuzz <target> [secs]', 'one libFuzzer target under ASan + UBSan (the fuzz preset)'],
  ['bin/dev doctor', 'one row per thing that can drift'],
  ['bin/dev doctor --disk', 'rank generated disk usage by worktree and show shared caches'],
  ['bin/dev doctor --fix', 'quarantine merged agent worktrees (including squash merges)'],
  ['bin/dev doctor --timings', 'time the inner loops against docs/standards/dev-loop.md budgets'],
  ['bin/dev help', 'this list'],
  ['bin/stop', 'remove stale daemon sockets under $XDG_RUNTIME_DIR/ulsp'],
  ['bin/check --files <paths>', 'tightest tier — format + guards on those files'],
  ['bin/check --changed', 'scoped tier — the affected subsystems only'],
  ['bin/check', 'full gate ≡ CI, sanitizers included. Once, before push'],
  ['bin/fmt', 'clang-format --write over tracked C/C++ sources'],
  ['bun run scripts/lint/index.ts', 'repo guards only'],
  ['bun test scripts/', "the guards' own tests + the change detector's"],
  [
    'bun run scripts/fixtures/gitignore-golden.ts',
    'regenerate gitignore golden expectations with real git (dev-time)',
  ],
  ['bun run scripts/changed.ts', 'print the affected-subsystem JSON (CI reads the same function)'],
  [
    'bun run scripts/release/version-check.ts --tag <tag>',
    'would this tag match the version in the tree? (vX.Y.Z or graph-lite-vX.Y.Z)',
  ],
  [
    'bun run scripts/repo-settings.ts --check',
    'diff the live GitHub repo settings against docs/engine/releasing.md (read-only)',
  ],
  // Dev-time QA on real repositories (docs/engine/qa.md) — never part of the gate.
  ...QA.map(([cmd, what]): [string, string] => [`bin/qa ${cmd}`, what]),
];

if (import.meta.main) {
  console.log('\nUniversal LSP — commands\n');
  for (const [cmd, what] of CATALOG) console.log(`  ${cmd.padEnd(33)} ${what}`);
  console.log('\nDocs: docs/README.md · Conventions: CLAUDE.md\n');
}
