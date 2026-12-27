#!/usr/bin/env bun
/**
 * Fresh clone → configured build tree, zero manual steps. Idempotent: re-run it
 * whenever local state is confusing.
 */
import { cli } from './lib/cli.ts';
import { has, run, runOrThrow } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import {
  clangFormatMismatch,
  installMissing,
  missingRequired,
  PINNED_CLANG_FORMAT,
  PINNED_CLANG_TIDY,
  prereqs,
  resolveClangFormat,
  resolveSymbolizer,
} from './lib/prereqs.ts';
import { lockTree } from './lib/tree-lock.ts';

cli({
  usage: 'bin/setup',
  about: 'Check (and with passwordless sudo install) the prerequisites, then configure build/dev.',
});

const shell = { has, run, runOrThrow };
// The binary the format gate will run; when the box has none, the pinned one is missing.
const CLANG_FORMAT =
  (await resolveClangFormat(process.env.CLANG_FORMAT, shell)).bin ?? PINNED_CLANG_FORMAT;
const PREREQS = prereqs(CLANG_FORMAT, resolveSymbolizer());

const installed = await installMissing(await missingRequired(PREREQS, shell), shell);
if (installed.length > 0) ok(`installed (apt, passwordless sudo): ${installed.join(' ')}`);

step('Checking prerequisites');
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
    ok(`${p.bin.padEnd(13)} ${(out.split('\n')[0] ?? '').slice(0, 60)}`);
    continue;
  }
  if (p.required) {
    fail(`${p.bin.padEnd(13)} MISSING — ${p.why}. Install: sudo apt install ${p.apt}`);
    blocked = true;
  } else {
    warn(`${p.bin.padEnd(13)} missing (optional) — ${p.why}. Install: sudo apt install ${p.apt}`);
  }
}
if (blocked) process.exit(1);

// First run downloads every pinned third-party archive (third_party/manifest.json,
// sha256-checked) into the shared CPM cache: network once, or a populated
// CPM_SOURCE_CACHE. Every later configure, tree and worktree reuses it.
step('Configuring the dev build tree (first run fetches pinned deps into the CPM cache)');
using lock = await lockTree('dev', 'bin/setup');
await runOrThrow(['cmake', '--preset', 'dev'], REPO_ROOT, lock.fds);

ok(
  'build/dev/compile_commands.json written — .clangd points clangd at it; ' +
    `other tools take the directory: ${PINNED_CLANG_TIDY} -p build/dev <file>`,
);

ok('Setup complete. Next: bin/check   (full gate)   ·   bin/dev doctor   (environment)');
