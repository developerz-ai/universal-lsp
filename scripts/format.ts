#!/usr/bin/env bun
/**
 * clang-format over every C/C++ source in the tree. `--check` fails without
 * writing (the gate + CI mode); bare invocation rewrites in place (`bin/fmt`).
 *
 * The agent never makes a formatting decision — .clang-format does.
 *
 * FILES COME FROM THE FILESYSTEM, NOT `git ls-files`. The first version asked
 * git, and in a tree where nothing was staged yet it found zero files, printed
 * "no C/C++ sources tracked yet", and exited 0 — a gate that answers with
 * silence instead of an error. CI caught the unformatted code on the very first
 * push, over a local run that had just reported green.
 *
 * THE VERSION IS PINNED. clang-format's output changes between major releases,
 * so an unpinned formatter means CI and a developer disagree about what
 * "formatted" means — which is the same class of bug as the local gate and CI
 * running different commands. `resolveClangFormat` finds the pinned major
 * (`clang-format-18`, then `$CLANG_FORMAT`, then `clang-format`) or the gate fails.
 */
import { Glob } from 'bun';

import { has, run, runOrThrow } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { PINNED_CLANG_FORMAT, resolveClangFormat } from './lib/prereqs.ts';

const SOURCES = '{graph-lite,engine,analysis,daemon,cli,tests,plugins}/**/*.{cpp,h,hpp,c,cc}';

const check = process.argv.includes('--check');

const probe = await resolveClangFormat(process.env.CLANG_FORMAT, { has, run });
if (probe.bin === null) {
  fail(
    `no ${PINNED_CLANG_FORMAT} found. Output differs between majors, so another one means ` +
      `your "formatted" and CI's disagree. Probed:\n  ${probe.rejected.join('\n  ')}\n` +
      `Fix: bin/setup, or: sudo apt install ${PINNED_CLANG_FORMAT}`,
  );
  process.exit(127);
}
const BIN = probe.bin;

const files: string[] = [];
for await (const rel of new Glob(SOURCES).scan({ cwd: REPO_ROOT })) files.push(rel);
files.sort();

if (files.length === 0) {
  // Not a pass. Every subsystem directory is committed, so zero matches means the
  // glob is wrong or the checkout is broken — either way the gate learned nothing.
  fail(`no C/C++ sources matched ${SOURCES} — the check verified nothing. Fix the glob.`);
  process.exit(1);
}

step(`${BIN} ${check ? '--check' : '--write'} (${files.length} files)`);

if (!check) {
  await runOrThrow([BIN, '-i', ...files], REPO_ROOT);
  ok('formatted');
  process.exit(0);
}

const res = await run([BIN, '--dry-run', '--Werror', ...files], REPO_ROOT);
if (res.code === 0) {
  ok(`${BIN} clean`);
  process.exit(0);
}

fail('clang-format found unformatted code. Fix: bin/fmt');
console.error(res.stderr.trim());
process.exit(1);
