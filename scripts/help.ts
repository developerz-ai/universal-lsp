#!/usr/bin/env bun
/**
 * The script catalog. CLAUDE.md points here rather than listing every command;
 * help.test.ts fails when a bin/ command is missing from it.
 */
import { COMMANDS as DEV } from './dev.ts';
import { cli } from './lib/cli.ts';
import { COMMANDS as PR } from './pr.ts';
import { COMMANDS as QA } from './qa/main.ts';
import { COMMANDS as RELEASE } from './release/main.ts';

export const CATALOG: Array<[string, string]> = [
  ['bin/setup', 'prerequisites → configure build/dev (clangd reads its compile database)'],
  ...DEV.map(({ usage, about }): [string, string] => [usage, about]),
  ['bin/check --files <paths>', 'tightest tier — format + guards on those files'],
  [
    'bin/check --changed',
    'before a push — the changed files, and the dev build and suite when they reach it',
  ],
  ['bin/check', 'everything, sanitizers included; 17-47 min. Before a release: no push needs it'],
  [
    'bin/check --deep',
    'what deep.yml runs before a release (fuzz, soak, TSan, SCIP ..), here: hours. `--group <job>`: one job of it',
  ],
  [
    'bin/fmt [--check] [--all | files...]',
    'format files of any kind: the given ones, or what differs from main',
  ],
  // A pull request's review round, through gh: threads → template → reply, wait, ci, merge.
  ...PR.map(({ usage, about }): [string, string] => [usage, about]),
  ...RELEASE.map(({ usage, about }): [string, string] => [usage, about]),
  ['bun run scripts/lint/index.ts', 'repo guards only'],
  ['bun test scripts/', "the guards' own tests + the change detector's"],
  [
    'bun run scripts/fixtures/gitignore-golden.ts',
    'regenerate gitignore golden expectations with real git (dev-time)',
  ],
  [
    'bun run scripts/fixtures/git-index.ts',
    'regenerate the `.git/index` fixtures and what real git tracks in each (dev-time)',
  ],
  [
    'bun run scripts/symbolize.ts <report or crash file> [--debug <path>]',
    "the functions and lines of a user's crash, from the release's debug archive",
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
  ...QA.map(({ usage, about }): [string, string] => [usage, about]),
];

if (import.meta.main) {
  cli({ usage: 'bin/dev help', about: 'List every command of this repository.' });
  console.log('\nUniversal LSP — commands\n');
  // A command too long for its column gets its own line.
  for (const [cmd, what] of CATALOG)
    console.log(`  ${cmd.length > 33 ? `${cmd}\n  ${' '.repeat(33)}` : cmd.padEnd(33)} ${what}`);
  console.log('\nDocs: docs/README.md · Conventions: CLAUDE.md\n');
}
