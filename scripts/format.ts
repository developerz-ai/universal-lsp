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
import { existsSync } from 'node:fs';
import { availableParallelism } from 'node:os';

import { Glob } from 'bun';

import { cli } from './lib/cli.ts';
import { has, run, runOrThrow } from './lib/cmd.ts';
import { exemptDirs } from './lib/format-exempt.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, step } from './lib/log.ts';
import { runPool } from './lib/pool.ts';
import { PINNED_CLANG_FORMAT, resolveClangFormat } from './lib/prereqs.ts';

const SOURCES = '{graph-lite,engine,analysis,daemon,cli,tests,plugins}/**/*.{cpp,h,hpp,c,cc}';

const { args: given, switches } = cli({
  usage: 'bin/fmt [--check] [files...]',
  about: 'Rewrite C/C++ sources with clang-format: the given ones, or all. --check only reports.',
  switches: ['--check'],
  args: [0, Number.POSITIVE_INFINITY],
});
const check = switches.has('--check');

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

// Given paths narrow the check to them (`bin/check --files`, scripts/lib/narrow.ts);
// none means the whole tree, as the gate and CI run it.
const files: string[] = [];
if (given.length > 0) {
  const glob = new Glob(SOURCES);
  const outside = given.filter((f) => !glob.match(f));
  if (outside.length > 0) {
    fail(`not a formatted C/C++ source (${SOURCES}): ${outside.join(' ')}. Fix: pass only those.`);
    process.exit(2);
  }
  files.push(...given.filter((f) => existsSync(`${REPO_ROOT}/${f}`)));
} else {
  for await (const rel of new Glob(SOURCES).scan({ cwd: REPO_ROOT })) files.push(rel);
}
files.sort();
// clang-format parses a file even where DisableFormat leaves it nothing to say:
// the vendored xxhash.h alone took 44 s and 3.4 GiB to report nothing.
const exempt = exemptDirs(REPO_ROOT, files);
const formatted = files.filter((f) => !exempt.some((dir) => f.startsWith(dir)));

if (files.length === 0 && given.length > 0) {
  ok('no given C/C++ source exists any more (deleted): nothing to check');
  process.exit(0);
}
if (files.length === 0) {
  // Not a pass. Every subsystem directory is committed, so zero matches means the
  // glob is wrong or the checkout is broken — either way the gate learned nothing.
  fail(`no C/C++ sources matched ${SOURCES} — the check verified nothing. Fix the glob.`);
  process.exit(1);
}

if (formatted.length === 0) {
  ok('every given source is exempt (DisableFormat): nothing to check');
  process.exit(0);
}

step(`${BIN} ${check ? '--check' : '--write'} (${formatted.length} files)`);

if (!check) {
  await runOrThrow([BIN, '-i', ...formatted], REPO_ROOT);
  ok('formatted');
  process.exit(0);
}

// clang-format reads its files one by one on one core: hand each core a share.
const jobs = availableParallelism();
const shares = Array.from({ length: Math.min(jobs, formatted.length) }, (_, i) =>
  formatted.filter((_, at) => at % jobs === i),
);
const results = await runPool(shares, jobs, (share) =>
  run([BIN, '--dry-run', '--Werror', ...share], REPO_ROOT),
);
if (results.every((res) => res.code === 0)) {
  ok(`${BIN} clean`);
  process.exit(0);
}

fail('clang-format found unformatted code. Fix: bin/fmt');
for (const res of results) if (res.code !== 0) console.error(res.stderr.trim());
process.exit(1);
