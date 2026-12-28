#!/usr/bin/env bun
/**
 * Fresh clone → script dependencies and a configured build tree, zero manual steps. Idempotent:
 * re-run it whenever local state is confusing. It prints what is wrong, and little else: an agent
 * reads all of it in every new worktree, and the 170 lines of a configure say nothing to it.
 */
import { cli } from './lib/cli.ts';
import { has, quietly, run, runOrThrow, stillRunning } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import {
  clangFormatMismatch,
  installMissing,
  missingRequired,
  PINNED_CLANG_FORMAT,
  prereqs,
  resolveClangFormat,
  resolveSymbolizer,
} from './lib/prereqs.ts';
import { lockTree } from './lib/tree-lock.ts';

cli({
  usage: 'bin/setup',
  about:
    'Check (and with passwordless sudo install) the prerequisites, install the script dependencies,\n' +
    'then configure build/dev.',
});

const shell = { has, run, runOrThrow };
// The binary the format gate will run; when the box has none, the pinned one is missing.
const CLANG_FORMAT =
  (await resolveClangFormat(process.env.CLANG_FORMAT, shell)).bin ?? PINNED_CLANG_FORMAT;
const PREREQS = prereqs(CLANG_FORMAT, resolveSymbolizer());

const installed = await installMissing(await missingRequired(PREREQS, shell), shell);
if (installed.length > 0) ok(`installed (apt, passwordless sudo): ${installed.join(' ')}`);

const found: string[] = [];
let blocked = false;
for (const p of PREREQS) {
  if (await has(p.bin)) {
    const out = (await run([p.bin, '--version'])).stdout;
    const mismatch = p.bin === CLANG_FORMAT ? clangFormatMismatch(out) : null;
    if (mismatch !== null) {
      fail(`${p.bin.padEnd(13)} ${mismatch}`);
      blocked = true;
      continue;
    }
    found.push(p.bin);
    continue;
  }
  if (p.required) {
    fail(`${p.bin.padEnd(13)} MISSING — ${p.why}. Install: sudo apt install ${p.apt}`);
    blocked = true;
  } else {
    warn(`${p.bin.padEnd(13)} missing (optional) — ${p.why}. Install: sudo apt install ${p.apt}`);
  }
}
ok(`tools: ${found.join(', ')}`);
if (blocked) process.exit(1);

await quietly(['bun', 'install', '--frozen-lockfile'], REPO_ROOT);
ok('script dependencies installed');

// First run downloads every pinned third-party archive (third_party/manifest.json,
// sha256-checked) into the shared CPM cache: network once, or a populated
// CPM_SOURCE_CACHE. Every later configure, tree and worktree reuses it.
step('Configuring the dev build tree (first run fetches pinned deps into the CPM cache)');
using lock = await lockTree('dev', 'bin/setup');
{
  using _alive = stillRunning('configuring', 30_000);
  await quietly(['cmake', '--preset', 'dev'], REPO_ROOT, lock.fds);
}

ok('build/dev configured; clangd reads its compile_commands.json, and bin/dev tidy is clang-tidy');

ok(
  'ready. bin/dev test <regex> builds and runs one suite · bin/check --files <paths> after an edit · ' +
    'bin/dev doctor when something looks wrong',
);
