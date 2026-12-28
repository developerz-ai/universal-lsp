#!/usr/bin/env bun
/**
 * bin/fmt: each file with what formats its kind, clang-format for C and C++, biome for scripts,
 * JSON, YAML and Markdown. `--check` fails without writing. The gate and CI ask it for all of the C
 * and C++; what biome holds has a step of its own.
 *
 * The agent never makes a formatting decision — .clang-format and biome.json do.
 *
 * ALL OF THEM COME FROM THE FILESYSTEM, NOT `git ls-files`. The first version asked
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

import { Glob } from 'bun';

import { cli } from './lib/cli.ts';
import { attach, has, run, runOrThrow, shellWord } from './lib/cmd.ts';
import { changedFiles, REPO_ROOT, UNKNOWN_BASE } from './lib/git.ts';
import { fail, ok, step, warn } from './lib/log.ts';
import { planWorkers } from './lib/mem-budget.ts';
import { BIOME } from './lib/narrow.ts';
import { runPool } from './lib/pool.ts';
import { PINNED_CLANG_FORMAT, resolveClangFormat } from './lib/prereqs.ts';
import { repoPaths } from './lib/repo-paths.ts';

const SOURCES = '{graph-lite,engine,analysis,daemon,cli,tests,plugins}/**/*.{cpp,h,hpp,c,cc}';
/** Named in the fix of a failed check; the whole list is seldom worth its length. */
const NAMED = 20;

const { args: given, switches } = cli({
  usage: 'bin/fmt [--check] [--all | files...]',
  about:
    'Format the given files, or what differs from origin/main: C and C++ with clang-format, the rest\n' +
    'that has a formatter with biome. --all: every C and C++ source. --check only reports, of every C and\n' +
    'C++ source where no file is given.',
  switches: ['--check', '--all'],
  args: [0, Number.POSITIVE_INFINITY],
});
const check = switches.has('--check');

/** Every C and C++ source there is, which is what the gate and CI ask about. */
function everySource(): string[] {
  const all = [...new Glob(SOURCES).scanSync({ cwd: REPO_ROOT })];
  if (all.length > 0) return all;
  // Not a pass. Every subsystem directory is committed, so zero matches means the
  // glob is wrong or the checkout is broken — either way the gate learned nothing.
  fail(`no C/C++ sources matched ${SOURCES} — the check verified nothing. Fix the glob.`);
  process.exit(1);
}

async function wanted(): Promise<string[]> {
  // bin/fmt goes to the checkout's root; BIN_FMT_CWD is where it was typed.
  if (given.length > 0) return repoPaths(given, REPO_ROOT, process.env.BIN_FMT_CWD ?? REPO_ROOT);
  if (check || switches.has('--all')) return everySource();
  const changed = await changedFiles();
  if (!changed.includes(UNKNOWN_BASE)) return changed;
  warn('origin/main is not known here, so every C and C++ source is formatted');
  return everySource();
}

// A deleted file has no format.
const files = (await wanted()).filter((f) => existsSync(`${REPO_ROOT}/${f}`)).sort();
const glob = new Glob(SOURCES);
const sources = files.filter((f) => glob.match(f));
// Its .clang-format says DisableFormat, and clang-format parses it all the same: the
// vendored xxhash.h alone took 44 s and 3.4 GiB to report nothing.
const formatted = sources.filter((f) => !f.startsWith('graph-lite/third_party/'));
const rest = files.filter((f) => !glob.match(f) && BIOME.test(f));
const left = files.filter((f) => !glob.match(f) && !BIOME.test(f));
if (left.length > 0) console.log(`nothing formats ${left.join(' ')}`);

/** clang-format's exit is the check's verdict; the files it names are the finding. */
async function unformatted(bin: string): Promise<string[]> {
  // It reads its files one by one: hand each worker a share, sized from
  // the memory budget rather than the core count.
  const jobs = planWorkers().aux;
  const shares = Array.from({ length: Math.min(jobs, formatted.length) }, (_, i) =>
    formatted.filter((_, at) => at % jobs === i),
  );
  const results = await runPool(shares, jobs, (share) =>
    run([bin, '--dry-run', '--Werror', ...share], REPO_ROOT),
  );
  const red = results.filter(({ code }) => code !== 0).map(({ stderr }) => stderr);
  const named = red.flatMap((text) =>
    [...text.matchAll(/^(.+?):\d+:\d+: error: code should be clang-formatted/gm)].map(
      (m) => m[1] as string,
    ),
  );
  if (red.length > 0 && named.length === 0) {
    fail(`${bin} failed:\n${red.join('')}`);
    process.exit(1);
  }
  return [...new Set(named)].sort();
}

if (formatted.length > 0) {
  const probe = await resolveClangFormat(process.env.CLANG_FORMAT, { has, run });
  if (probe.bin === null) {
    fail(
      `no ${PINNED_CLANG_FORMAT} found. Output differs between majors, so another one means ` +
        `your "formatted" and CI's disagree. Probed:\n  ${probe.rejected.join('\n  ')}\n` +
        `Fix: bin/setup, or: sudo apt install ${PINNED_CLANG_FORMAT}`,
    );
    process.exit(127);
  }
  step(`${probe.bin} ${check ? '--check' : '--write'} (${formatted.length} files)`);
  if (check) {
    const bad = await unformatted(probe.bin);
    if (bad.length > 0) {
      const more = bad.length > NAMED ? ` and ${bad.length - NAMED} more: bin/fmt --all` : '';
      const names = bad.slice(0, NAMED).map(shellWord).join(' ');
      fail(`${bad.length} file(s) are not formatted. Fix: bin/fmt ${names}${more}`);
      process.exit(1);
    }
    ok(`${probe.bin} clean`);
  } else await runOrThrow([probe.bin, '-i', ...formatted], REPO_ROOT);
}

if (rest.length > 0) {
  // A finding it cannot fix fails the gate too, so it is this command's as well.
  // Its infos fail nothing, and are pages.
  const biome = ['bunx', '--no-install', 'biome', 'check', '--diagnostic-level=warn'];
  biome.push('--no-errors-on-unmatched');
  const code = await attach([...biome, ...(check ? [] : ['--write']), ...rest], REPO_ROOT);
  if (code !== 0) process.exit(code);
}
if (!check) ok(`formatted ${formatted.length + rest.length} file(s)`);
