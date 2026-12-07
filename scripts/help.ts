#!/usr/bin/env bun
/** The script catalog. CLAUDE.md points here rather than listing every command. */
const CATALOG: Array<[string, string]> = [
  ['bin/setup', 'prerequisites → configure build/dev → link compile_commands.json'],
  ['bin/dev build [preset]', 'build (dev | dev-lite | asan | tsan | fuzz | bench | release)'],
  ['bin/dev test [regex]', 'run the suite, or the tests matching regex'],
  ['bin/dev asan', 'configure + build + test under ASan/UBSan'],
  ['bin/dev tsan [regex]', 'configure + build + test under ThreadSanitizer'],
  ['bin/dev bench [args]', 'build the bench preset, run graph_lite_bench with args'],
  ['bin/dev run <target>', 'build + run one binary'],
  ['bin/dev doctor', 'one row per thing that can drift'],
  ['bin/stop', 'remove stale daemon sockets under $XDG_RUNTIME_DIR/ulsp'],
  ['bin/check --files <paths>', 'tightest tier — format + guards on those files'],
  ['bin/check --changed', 'scoped tier — the affected subsystems only'],
  ['bin/check', 'full gate ≡ CI, sanitizers included. Once, before push'],
  ['bin/fmt', 'clang-format --write over tracked C/C++ sources'],
  ['bun run scripts/lint/index.ts', 'repo guards only'],
  ['bun test scripts/', "the guards' own tests + the change detector's"],
  ['bun run scripts/vendor/sync.ts', 'fetch third_party/ at its pins (dev-time; --pin to bump)'],
  ['bun run scripts/changed.ts', 'print the affected-subsystem JSON (CI reads the same function)'],
];

console.log('\nUniversal LSP — commands\n');
for (const [cmd, what] of CATALOG) console.log(`  ${cmd.padEnd(30)} ${what}`);
console.log('\nDocs: docs/README.md · Conventions: CLAUDE.md\n');
