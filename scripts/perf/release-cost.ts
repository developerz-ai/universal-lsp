#!/usr/bin/env bun
/**
 * The cost of the binary that ships: the instructions of indexing our samples of each language
 * (tests/plugins), beside those of the last release. Run by the rehearsal of a release, on the static
 * binary that it packaged (docs/engine/releasing.md#the-rehearsal).
 *
 * Every other gate counts a build with GCC and glibc, and what ships is clang with musl. One more bit
 * in a struct of tree-sitter's made musl copy it byte by byte: Elixir took 42% more time in the first
 * rehearsal of 1.7, and 2% more in each build that a check looks at. Here it is 84% more instructions.
 *
 *   bun run scripts/perf/release-cost.ts <ulsp binary> [--against <ulsp binary>]
 *
 * By language, for a sum of all of them would have hidden that one. And held to the binary of the last
 * release, not to numbers in the tree: both index the same samples on one machine, so a new sample, a
 * new valgrind or another CPU moves neither, and nobody has to pin anything again. Only what got dearer
 * fails. What a file of a new kind costs cannot be compared, and that is said.
 */
import { cpSync, existsSync, mkdirSync, readdirSync } from 'node:fs';
import { join, resolve } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { planWorkers } from '../lib/mem-budget.ts';
import { runPool } from '../lib/pool.ts';
import { scratchDir } from '../lib/scratch.ts';
import { INSTALL_SCRIPT, runInstaller, SmokeError } from '../release/install-smoke.ts';

export const SAMPLES = 'tests/plugins';
/**
 * From 1.6.0 to 1.7.0, a release with much that was new, no language with 15 million instructions or more
 * took over 6% more. One binary counts the same within 0.3%.
 */
export const TOLERANCE = 0.15;
/**
 * And by no less than this many. To start takes 6 to 7 million, nearly all of what a small sample costs:
 * JSON's took 14.5% more in 1.7.0, and that was 0.9 million, a third of a millisecond at each start.
 */
export const LEAST_MORE = 2_000_000;
/** A language that is not compared is said; where most are not, nothing was measured. */
const LEAST_COMPARED = 0.8;

export class ReleaseCostError extends Error {
  override name = 'ReleaseCostError';
}

/** The index of one language's samples, by one binary. */
export interface Cost {
  instructions: number;
  files: number;
  symbols: number;
}

export interface Row {
  language: string;
  last: Cost;
  now: Cost;
  /** now / last - 1; null where they did not index the same files. */
  delta: number | null;
}

/** What cachegrind counted, from its summary on stderr: `I   refs:      110,115,218`. */
export function counted(stderr: string): number {
  const [, said = ''] = /^==\d+== I +refs: +([\d,]+)$/m.exec(stderr) ?? [];
  const n = Number(said.replaceAll(',', ''));
  if (!Number.isInteger(n) || n <= 0)
    throw new ReleaseCostError(`cachegrind reported no instruction count:\n${stderr}`);
  return n;
}

export const compared = (language: string, last: Cost, now: Cost): Row => ({
  language,
  last,
  now,
  delta: last.files === now.files ? now.instructions / last.instructions - 1 : null,
});

const million = (n: number) => `${(n / 1e6).toFixed(1)}M`;
const percent = (x: number) => `${x >= 0 ? '+' : ''}${(x * 100).toFixed(1)}%`;

export function table(rows: readonly Row[], lastVersion: string): string {
  const head = `| language | ${lastVersion} | now | delta | symbols |\n| --- | --- | --- | --- | --- |`;
  const dearestFirst = [...rows].sort((a, b) => (b.delta ?? -1) - (a.delta ?? -1));
  return [
    head,
    ...dearestFirst.map(({ language, last, now, delta }) => {
      const symbols =
        last.symbols === now.symbols ? now.symbols : `${last.symbols} → ${now.symbols}`;
      const change = delta === null ? `${last.files} → ${now.files} files` : percent(delta);
      return `| ${language} | ${million(last.instructions)} | ${million(now.instructions)} | ${change} | ${symbols} |`;
    }),
  ].join('\n');
}

/** Why these rows are red, or undefined. Throws where they compare too little to say anything. */
export function verdict(rows: readonly Row[], lastVersion: string): string | undefined {
  const both = rows.filter(({ delta }) => delta !== null);
  if (rows.length === 0 || both.length < rows.length * LEAST_COMPARED)
    throw new ReleaseCostError(
      `${both.length} of ${rows.length} languages can be compared with ulsp ${lastVersion}, which says ` +
        `nothing. Each is a directory of ${SAMPLES}, and both binaries have to index the same files of it`,
    );
  const dearer = both.filter(
    ({ delta, last, now }) =>
      (delta ?? 0) > TOLERANCE && now.instructions - last.instructions > LEAST_MORE,
  );
  const [worst] = [...dearer].sort((a, b) => (b.delta ?? 0) - (a.delta ?? 0));
  if (worst === undefined) return undefined;
  const all = dearer.map(({ language, delta }) => `${language} ${percent(delta ?? 0)}`).join(', ');
  return (
    `to index our samples takes the binary that ships more than ${TOLERANCE * 100}% more instructions ` +
    `than ulsp ${lastVersion}: ${all}.\n` +
    '   Where no other perf check is red it is the static build: look at what calls memmove and memcpy\n' +
    '   first, as docs/gotchas.md says ("The published Linux binary is slower than the last one").\n' +
    `   Where: valgrind --tool=callgrind <each of the two> init ${SAMPLES}/${worst.language}, with ulsp.debug of its\n` +
    '   debug archive beside it. Worth it: say why in the release PR; from that release on it is the measure'
  );
}

/** The instructions of `ulsp init` over the samples in `root`, by one thread and from nothing. */
async function cost(ulsp: string, root: string, home: string): Promise<Cost> {
  mkdirSync(home, { recursive: true, mode: 0o700 });
  const argv = [
    ...['valgrind', '--tool=cachegrind', '--cache-sim=no', '--cachegrind-out-file=/dev/null'],
    ...[ulsp, 'init', root, '--no-marker', '--json'],
  ];
  const done = await run(argv, home, {
    ...process.env,
    XDG_CACHE_HOME: home,
    XDG_STATE_HOME: home,
    XDG_RUNTIME_DIR: home,
    ULSP_MAX_THREADS: '1',
    ULSP_NO_UPDATE_CHECK: '1',
  });
  if (done.code !== 0)
    throw new ReleaseCostError(`\`${argv.join(' ')}\` exited ${done.code}: ${done.stderr}`);
  const { files, symbols } = JSON.parse(done.stdout).data?.index ?? {};
  if (!Number.isInteger(files) || !Number.isInteger(symbols))
    throw new ReleaseCostError(`${ulsp} init of ${root} says no files: ${done.stdout}`);
  return { instructions: counted(done.stderr), files, symbols };
}

const versionOf = async (ulsp: string) => {
  const done = await run([ulsp, '--version']);
  if (done.code !== 0)
    throw new ReleaseCostError(`${ulsp} --version exited ${done.code}: ${done.stderr}`);
  return done.stdout.trim();
};

async function main(): Promise<number> {
  const { args, values } = cli({
    usage: 'bun run scripts/perf/release-cost.ts <ulsp binary> [--against <ulsp binary>]',
    about:
      'Fail when indexing our samples of a language costs a release binary more than the last release.\n' +
      '--against  the binary to compare with (default: the latest release, installed for this alone)',
    valued: ['--against'],
    args: [1, 1],
  });
  if (Bun.which('valgrind') === null)
    throw new ReleaseCostError('valgrind is not installed. Fix: sudo apt install valgrind');
  const ulsp = resolve(args[0] as string);
  if (!existsSync(ulsp)) throw new ReleaseCostError(`no binary at ${ulsp}`);
  using scratch = scratchDir('ulsp-release-cost-');
  const given = values['--against'];
  const last = given
    ? resolve(given)
    : await runInstaller(`scripts/install/${INSTALL_SCRIPT}`, join(scratch.dir, 'last'));
  if (!existsSync(last)) throw new ReleaseCostError(`no binary at ${last}`);
  const [version, lastVersion] = await Promise.all([versionOf(ulsp), versionOf(last)]);

  const languages = readdirSync(`${REPO_ROOT}/${SAMPLES}`, { withFileTypes: true })
    .filter((entry) => entry.isDirectory())
    .map(({ name }) => name);
  step(`ulsp ${version} against ${lastVersion}, over the samples of ${languages.length} languages`);
  // Out of this checkout: ulsp reads the git index of a file's repository, and what that costs is of ours.
  const samples = join(scratch.dir, 'samples');
  cpSync(`${REPO_ROOT}/${SAMPLES}`, samples, { recursive: true });
  const jobs = languages.flatMap((language) =>
    [last, ulsp].map((bin, i) => ({ bin, language, home: join(scratch.dir, `${i}`, language) })),
  );
  const costs = await runPool(jobs, planWorkers().aux, ({ bin, language, home }) =>
    cost(bin, join(samples, language), home),
  );
  const rows = languages.map((language, i) =>
    compared(language, costs[2 * i] as Cost, costs[2 * i + 1] as Cost),
  );
  console.log(table(rows, lastVersion));
  const why = verdict(rows, lastVersion);
  if (why !== undefined) {
    fail(`release cost: ${why}`);
    return 1;
  }
  ok(
    `release cost: no language takes ulsp ${version} more than ${TOLERANCE * 100}% above ${lastVersion}`,
  );
  return 0;
}

if (import.meta.main) {
  try {
    process.exit(await main());
  } catch (error) {
    if (!(error instanceof ReleaseCostError || error instanceof SmokeError)) throw error;
    fail(`release cost: ${error.message}`);
    process.exit(1);
  }
}
