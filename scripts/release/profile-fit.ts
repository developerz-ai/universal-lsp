#!/usr/bin/env bun
/**
 * Does the profile of the release binary still fit the code, and the compiler it is given to?
 *
 *   bun run scripts/release/profile-fit.ts <build tree>
 *
 * Clang finds a function's counts by its name and by a hash of its shape. A function that was edited
 * has none and is compiled as if there were no profile, which is right and says nothing. A new compiler
 * may hash another way, and a static function has the path of its file in its name: then all of them
 * lose theirs, the release is a sixth slower, and nothing is red. So every release build asks here.
 *
 * The compiler is asked itself: the hottest files of the profile are compiled once more, as the build
 * did but to count instead of with the counts, and what comes out says the name and the hash that this
 * compiler has for each function now. That is a minute, and exact.
 *
 * docker/release.Dockerfile runs it in the container, with nothing there but what this file imports.
 */
import { availableParallelism } from 'node:os';
import { join } from 'node:path';

import { cli } from '../lib/cli.ts';
import { argvOf, type CompileCommand } from '../lib/compile-commands.ts';
import { fail, ok, warn } from '../lib/log.ts';

/**
 * The share of the functions, and of all that was counted in them, that has to find its counts: the gain
 * goes with it. Measured 2026-12-30, with the profile that Alpine's clang 21 made. On its own sources and
 * on those of 52 commits later: the same, so a release or two does not wear it out. Clang 22 found 87 % of
 * the functions and 68 % of the counts, clang 19 found 81 and 60 %: one hot function of tree-sitter has 14 %.
 * A build at another path leaves 47 % of the counts at the best, a compiler that hashes another way none.
 * So this is under what a new compiler on a runner costs, which is said and stops no release, and above
 * what means that the profile is not used.
 */
export const LEAST = 0.6;
/** Under it a part of the gain is gone, and the log says so. */
const WHOLE = 0.9;
/** Files that are asked about: with what they include, 1,451 functions and 74 % of all counts. */
const FILES = 16;
/** A file with fewer is a grammar's parser: one function, or two, and up to a minute to compile. */
const FEWEST = 4;

export interface Counted {
  /** One for each shape it was seen in: a function of a header may be several. */
  hashes: Set<bigint>;
  /** How often its blocks ran, all together. */
  count: number;
}

/** The functions of a profile, from `llvm-profdata merge --text`. */
export function countedIn(text: string): Map<string, Counted> {
  const counted = new Map<string, Counted>();
  const record =
    /^(.+)\n# Func Hash:\n(\d+)\n# Num Counters:\n\d+\n# Counter Values:\n((?:\d+\n)+)/gm;
  for (const [, name = '', hash = '', values = ''] of `${text}\n`
    .replaceAll('\r\n', '\n')
    .matchAll(record)) {
    const seen = counted.get(name) ?? { hashes: new Set<bigint>(), count: 0 };
    seen.hashes.add(BigInt(hash));
    for (const value of values.trimEnd().split('\n')) seen.count += Number(value);
    counted.set(name, seen);
  }
  return counted;
}

/** The file of a static function, which is part of its name in a profile: `/src/a.cpp;name`. */
const fileOf = (name: string) =>
  name.includes(';') ? name.slice(0, name.lastIndexOf(';')) : undefined;

/** The files whose static functions ran most, the first one first: a name says of no other its file. */
export function hottest(counted: ReadonlyMap<string, Counted>, most = FILES): string[] {
  const files = new Map<string, { functions: number; count: number }>();
  for (const [name, { count }] of counted) {
    const file = fileOf(name);
    if (file === undefined) continue;
    const all = files.get(file) ?? { functions: 0, count: 0 };
    files.set(file, { functions: all.functions + 1, count: all.count + count });
  }
  return [...files]
    .filter(([, { functions }]) => functions >= FEWEST)
    .sort(([a, x], [b, y]) => y.count - x.count || (a < b ? -1 : 1))
    .slice(0, most)
    .map(([file]) => file);
}

export interface Probe {
  /** The file, spelled as the build spells it: so it is in the names of its static functions. */
  source: string;
  /** Prints the file as LLVM's text, with the record of each function that would be counted. */
  argv: string[];
  cwd: string;
  /** The profile that the build gave it. */
  profile?: string;
}

/** Options that go with their value: what the build writes, which here goes to the output. */
const WRITES = ['-o', '-MF', '-MT'];

export function probeOf(command: CompileCommand): Probe {
  const all = argvOf(command);
  // `cmake -E env .. ccache <compiler>`, where the machine has ccache.
  const argv = all.slice(
    all.findLastIndex((word) => /(?:^|[\\/])ccache(?:\.exe)?$/.test(word)) + 1,
  );
  const probe: Probe = { source: '', argv: [], cwd: command.directory };
  for (let i = 0; i < argv.length; i++) {
    const word = argv[i] as string;
    if (WRITES.includes(word)) i++;
    else if (word === '-c') probe.source = argv[++i] ?? '';
    // Made with the profile's options, and it is read as text all the same.
    else if (word === '-Xclang' && argv[i + 1] === '-include-pch') i += 3;
    else if (word.startsWith('-fprofile-use=')) probe.profile = word.slice(word.indexOf('=') + 1);
    else if (word !== '-MD') probe.argv.push(word);
  }
  probe.argv.push('-fprofile-generate', '-g0', '-w', '-S', '-emit-llvm', '-o', '-', probe.source);
  return probe;
}

/** The name of a function as LLVM keeps it beside the counters. */
const keyOf = (name: string) =>
  new Bun.CryptoHasher('md5').update(name).digest().readBigUInt64LE(0);

/** What of `files` finds its counts, where `now` has the hashes that the compiler has for each name. */
export function fitOf(
  counted: ReadonlyMap<string, Counted>,
  files: readonly string[],
  now: ReadonlyMap<bigint, ReadonlySet<bigint>>,
): { functions: number; counts: number } {
  const asked = { functions: 0, counts: 0 };
  const found = { functions: 0, counts: 0 };
  for (const [name, { hashes, count }] of counted) {
    const file = fileOf(name);
    const have = now.get(keyOf(name));
    // A static function that is gone counts as one that found nothing. Of any other nobody knows
    // whose it was, so it is asked about where one of the files has it.
    if (file === undefined ? have === undefined : !files.includes(file)) continue;
    asked.functions++;
    asked.counts += count;
    if (have === undefined || hashes.isDisjointFrom(have)) continue;
    found.functions++;
    found.counts += count;
  }
  return {
    functions: found.functions / Math.max(1, asked.functions),
    counts: found.counts / Math.max(1, asked.counts),
  };
}

const FIX = 'bin/dev profile-release (docs/engine/releasing.md#the-profile)';

/** A tool said no: its own words say why. */
class ToolError extends Error {}

async function output(argv: string[], cwd: string): Promise<string> {
  const proc = Bun.spawn(argv, { cwd, stdin: 'ignore', stdout: 'pipe', stderr: 'pipe' });
  const [text, errors, code] = await Promise.all([
    new Response(proc.stdout).text(),
    new Response(proc.stderr).text(),
    proc.exited,
  ]);
  if (code !== 0) throw new ToolError(`${argv.join(' ')}\nexited ${code}: ${errors.trim()}`);
  return text;
}

/**
 * The key and the hash of each function in LLVM's text, both written there as signed numbers. The name
 * of the record is quoted where it needs it: `?` and `@` are in all that Windows mangles.
 */
export const recordsIn = (ir: string): Array<[key: bigint, hash: bigint]> =>
  [...ir.matchAll(/^@"?__profd_[^\n]*?\{ i64 (-?\d+), i64 (-?\d+),/gm)].map(
    ([, key = '', hash = '']) => [
      BigInt.asUintN(64, BigInt(key)),
      BigInt.asUintN(64, BigInt(hash)),
    ],
  );

async function main(build: string): Promise<number> {
  const commands = (await Bun.file(
    join(build, 'compile_commands.json'),
  ).json()) as CompileCommand[];
  const probes = new Map(commands.map(probeOf).map((probe) => [probe.source, probe]));
  const [first] = [...probes.values()].filter(({ profile }) => profile !== undefined);
  if (first?.profile === undefined) {
    fail(`${build} was built with no profile. Fix: configure it with -DULSP_PROFILE=use`);
    return 1;
  }
  const [compiler = ''] = first.argv;
  const tool = (await output([compiler, '-print-prog-name=llvm-profdata'], first.cwd)).trim();
  const text = join(build, 'profile.txt');
  await output([tool, 'merge', '--text', '-o', text, first.profile], first.cwd);
  const counted = countedIn(await Bun.file(text).text());
  const files = hottest(counted);

  const now = new Map<bigint, Set<bigint>>();
  const left = files.flatMap((file) => probes.get(file) ?? []);
  const worker = async () => {
    for (let probe = left.shift(); probe !== undefined; probe = left.shift())
      for (const [key, hash] of recordsIn(await output(probe.argv, probe.cwd)))
        now.set(key, (now.get(key) ?? new Set()).add(hash));
  };
  await Promise.all(Array.from({ length: availableParallelism() }, worker));

  const fit = fitOf(counted, files, now);
  const percent = (share: number) => `${Math.floor(share * 100)}%`;
  const said =
    `the profile fits ${percent(fit.functions)} of the functions in its ${files.length} hottest ` +
    `file(s), and ${percent(fit.counts)} of what was counted in them`;
  const least = Math.min(fit.functions, fit.counts);
  if (least >= WHOLE) {
    ok(said);
    return 0;
  }
  if (least >= LEAST) {
    warn(`${said}. A new one gives the rest back: ${FIX}`);
    return 0;
  }
  const version = (await output([compiler, '--version'], first.cwd)).split('\n')[0];
  fail(
    `${said}: less than ${percent(LEAST)}, so the binary would be slower and nobody would know.`,
  );
  console.error(`   the compiler: ${version}`);
  const gone = files.filter((file) => !probes.has(file));
  if (gone.length > 0) console.error(`   not built from there any more: ${gone.join(', ')}`);
  console.error(`   Fix: ${FIX}`);
  return 1;
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/release/profile-fit.ts <build tree>',
    about: 'The share of the hot functions that find their counts in the profile of a build.',
    args: [1, 1],
  });
  try {
    process.exit(await main(args[0] as string));
  } catch (error) {
    if (!(error instanceof ToolError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
