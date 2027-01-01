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
 * compiler has for each function now. That is a minute, and exact. The first of them is also compiled with
 * the very options of the build: did the compiler take the counts? When nothing fits, that says whether the
 * profile is at fault or what the compiler is told of it.
 *
 * docker/release.Dockerfile runs it in the container, with nothing there but what this file imports.
 */
import { availableParallelism } from 'node:os';
import { join, resolve } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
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
  /** How often its blocks ran, by the hash of each shape it was seen in: a function of a header may have several. */
  shapes: Map<bigint, number>;
  /** All of them together. */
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
    const seen = counted.get(name) ?? { shapes: new Map<bigint, number>(), count: 0 };
    const ran = values
      .trimEnd()
      .split('\n')
      .reduce((sum, value) => sum + Number(value), 0);
    const shape = BigInt(hash);
    seen.shapes.set(shape, (seen.shapes.get(shape) ?? 0) + ran);
    seen.count += ran;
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
  /** Prints the file as LLVM's text, with the record of each function that would be counted. */
  counting: string[];
  /** Prints it as the build compiles it, with what the profile gave. */
  using: string[];
  cwd: string;
  /** The profile that the build gave it. */
  profile?: string;
}

/** Options that go with their value: what the build writes, which here goes to the output. */
const WRITES = ['-o', '-MF', '-MT'];

function probeOf(command: CompileCommand, source: string): Probe {
  const all = argvOf(command);
  // `cmake -E env .. ccache <compiler>`, where the machine has ccache.
  const argv = all.slice(
    all.findLastIndex((word) => /(?:^|[\\/])ccache(?:\.exe)?$/.test(word)) + 1,
  );
  const options: string[] = [];
  let profile: string | undefined;
  for (let i = 0; i < argv.length; i++) {
    const word = argv[i] as string;
    if (WRITES.includes(word) || word === '-c') i++;
    // Made with the profile's options, and it is read as text all the same.
    else if (word === '-Xclang' && argv[i + 1] === '-include-pch') i += 3;
    else if (word.startsWith('-fprofile-use=')) profile = word.slice(word.indexOf('=') + 1);
    else if (word !== '-MD') options.push(word);
  }
  const print = ['-g0', '-w', '-S', '-emit-llvm', '-o', '-', source];
  return {
    counting: [...options, '-fprofile-generate', ...print],
    using: [...options, `-fprofile-use=${profile}`, ...print],
    cwd: command.directory,
    ...(profile !== undefined && { profile }),
  };
}

const slashed = (path: string) => path.replaceAll('\\', '/');

/**
 * A probe for each file that Ninja compiles, by its path as the compiler is given it: so it is in the
 * names of its static functions. That is the path in `ninja`, the text of build.ninja. On Windows
 * compile_commands.json has another: CMake writes `D:\\a\\x.c` there for people's tools, and for clang++
 * `D:/a/x.c` into build.ninja (cmGlobalNinjaGenerator::EncodePath).
 */
export function probesOf(commands: readonly CompileCommand[], ninja: string): Map<string, Probe> {
  const compiled = new Map<string, string>();
  for (const [, path = ''] of ninja.matchAll(
    /^build [^\n]*?: C(?:XX)?_COMPILER__\S* ((?:\$.|[^\s$])+)/gm,
  )) {
    const source = path.replace(/\$(.)/g, '$1');
    compiled.set(slashed(source), source);
  }
  return new Map(
    commands.flatMap((command) => {
      const source = compiled.get(slashed(command.file));
      return source === undefined ? [] : [[source, probeOf(command, source)] as const];
    }),
  );
}

/** The name of a function as LLVM keeps it beside the counters. */
const keyOf = (name: string) =>
  new Bun.CryptoHasher('md5').update(name).digest().readBigUInt64LE(0);

export interface Fit {
  /** The shares that find their counts: of the functions, and of all that was counted in them. */
  functions: number;
  counts: number;
  /** How many functions that is of, and how many of them the compiler has by name, of any shape. */
  asked: number;
  known: number;
}

/** What of `files` finds its counts, where `now` has the hashes that the compiler has for each name. */
export function fitOf(
  counted: ReadonlyMap<string, Counted>,
  files: readonly string[],
  now: ReadonlyMap<bigint, ReadonlySet<bigint>>,
): Fit {
  const asked = { functions: 0, counts: 0 };
  const found = { functions: 0, counts: 0 };
  let known = 0;
  for (const [name, { shapes, count }] of counted) {
    const file = fileOf(name);
    const have = now.get(keyOf(name));
    // A static function that is gone counts as one that found nothing. Of any other nobody knows
    // whose it was, so it is asked about where one of the files has it.
    if (file === undefined ? have === undefined : !files.includes(file)) continue;
    asked.functions++;
    asked.counts += count;
    if (have === undefined) continue;
    known++;
    // What was counted in a shape that the compiler has no more is lost, also where it has another one.
    const kept = [...shapes].filter(([hash]) => have.has(hash));
    if (kept.length > 0) found.functions++;
    for (const [, ran] of kept) found.counts += ran;
  }
  return {
    functions: found.functions / Math.max(1, asked.functions),
    counts: found.counts / Math.max(1, asked.counts),
    asked: asked.functions,
    known,
  };
}

const FIX = 'bin/dev profile-release (docs/engine/releasing.md#the-profile)';

/** A tool said no: its own words say why. */
class ToolError extends Error {}

async function output(argv: string[], cwd: string): Promise<string> {
  const { code, stdout, stderr } = await run(argv, cwd);
  if (code !== 0) throw new ToolError(`${argv.join(' ')}\nexited ${code}: ${stderr.trim()}`);
  return stdout;
}

/**
 * The key and the hash of each function in LLVM's text, both written there as signed numbers. The name
 * of the record is quoted where it needs it: `?` and `@` are in all that Windows mangles. It is the
 * function's but for some letters (`/a.c;f` is `_a.c_f`), and to be read by people.
 */
export const recordsIn = (ir: string): Array<{ name: string; key: bigint; hash: bigint }> =>
  [...ir.matchAll(/^@"?__profd_([^\n]*?)"? = [^\n]*?\{ i64 (-?\d+), i64 (-?\d+),/gm)].map(
    ([, name = '', key = '', hash = '']) => ({
      name,
      key: BigInt.asUintN(64, BigInt(key)),
      hash: BigInt.asUintN(64, BigInt(hash)),
    }),
  );

/** `functions` that LLVM's text defines, and to how many of them the profile gave `counts`. */
function takenIn(ir: string): { functions: number; counts: number } {
  const defined = [...ir.matchAll(/^define [^\n]*$/gm)].map(([line]) => line);
  return {
    functions: defined.length,
    counts: defined.filter((line) => / !prof !\d+/.test(line)).length,
  };
}

const percent = (share: number) => `${Math.floor(share * 100)}%`;

/** Two lists that should have most in common, and have nothing: the first of each says why. */
function nothingInCommon(what: string, profile: string[], theirs: string, others: string[]): void {
  console.error(
    `   compared ${profile.length} ${what} with ${others.length} of the ${theirs}: none in common`,
  );
  console.error(`     the first of the profile: ${profile[0]}`);
  console.error(`     the first of the ${theirs}: ${others[0]}`);
}

async function main(build: string): Promise<number> {
  const read = (name: string) => Bun.file(join(build, name)).text();
  const commands = JSON.parse(await read('compile_commands.json')) as CompileCommand[];
  const probes = probesOf(commands, await read('build.ninja'));
  const first = [...probes.values()].find(({ profile }) => profile !== undefined);
  if (first?.profile === undefined) {
    fail(`${build} was built with no profile. Fix: configure it with -DULSP_PROFILE=use`);
    return 1;
  }
  const [compiler = ''] = first.counting;
  const tool = (await output([compiler, '-print-prog-name=llvm-profdata'], first.cwd)).trim();
  const text = join(build, 'profile.txt');
  await output([tool, 'merge', '--text', '-o', text, first.profile], first.cwd);
  const counted = countedIn(await Bun.file(text).text());
  const files = hottest(counted);

  const now = new Map<bigint, Set<bigint>>();
  const names: string[] = [];
  // A file that is built without the profile takes nothing from it, however well it would fit.
  const built = files.filter((file) => probes.get(file)?.profile !== undefined);
  const left = [...built];
  /** The files with a function whose shape the profile has. */
  const fitting = new Set<string>();
  const shapes = new Map([...counted].map(([name, it]) => [keyOf(name), it.shapes]));
  const worker = async () => {
    for (let file = left.shift(); file !== undefined; file = left.shift()) {
      const probe = probes.get(file) as Probe;
      for (const { name, key, hash } of recordsIn(await output(probe.counting, probe.cwd))) {
        names.push(name);
        now.set(key, (now.get(key) ?? new Set()).add(hash));
        if (shapes.get(key)?.has(hash)) fitting.add(file);
      }
    }
  };
  await Promise.all(Array.from({ length: availableParallelism() }, worker));
  // Whether the options of the build bring the profile in: asked of a file that has counts to take.
  // Apple's clang crashes as it writes this down, after a build with the same options that went
  // well: that is no reason to stop a release whose profile fits.
  const shown = built.find((file) => fitting.has(file)) ?? built[0];
  const hot = shown === undefined ? undefined : probes.get(shown);
  const answer =
    hot &&
    (await output(hot.using, hot.cwd).then(takenIn, (error: unknown) => {
      if (error instanceof ToolError) return error;
      throw error;
    }));

  const fit = fitOf(counted, files, now);
  const said =
    `the profile fits ${percent(fit.functions)} of the functions in its ${files.length} hottest ` +
    `file(s), and ${percent(fit.counts)} of what was counted in them`;
  const taken = answer instanceof ToolError ? undefined : answer;
  if (answer instanceof ToolError)
    warn(`the compiler does not say what it takes of the profile: ${answer.message}`);
  const took =
    taken &&
    `with the options of the build the compiler has ${shown}: counts for ${taken.counts} of its ` +
      `${taken.functions} functions`;
  const least = Math.min(fit.functions, fit.counts);
  if (least >= LEAST && taken?.counts !== 0) {
    if (least >= WHOLE) ok(said);
    else
      warn(
        `${said}. A new one gives back what code has changed since, and not what is of another CPU: ${FIX}`,
      );
    if (took) console.log(`   ${took}`);
    return 0;
  }

  if (least < LEAST)
    fail(
      `${said}: less than ${percent(LEAST)}, so the binary would be slower and nobody would know.`,
    );
  else fail(`${said}, and the compiler takes nothing from it`);
  const version = (await output([compiler, '--version'], first.cwd)).split('\n')[0];
  console.error(`   the compiler: ${version}`);
  if (built.length === 0) nothingInCommon('file(s)', files, 'build', [...probes.keys()]);
  else {
    const gone = files.filter((file) => !probes.has(file));
    if (gone.length > 0) console.error(`   not built from there any more: ${gone.join(', ')}`);
    const without = files.filter((file) => probes.has(file) && !built.includes(file));
    if (without.length > 0) console.error(`   built without the profile: ${without.join(', ')}`);
    const asked = [...counted.keys()].filter((name) => built.includes(fileOf(name) ?? ''));
    if (fit.known === 0) nothingInCommon('function(s)', asked, 'compiler', names);
    else console.error(`   compared ${fit.asked} function(s): ${fit.known} have the same name`);
    if (took) console.error(`   ${took}`);
  }
  // Which of the two it is: the options bring nothing, or the profile is of other code.
  console.error(
    `   Fix: ${taken?.counts === 0 ? 'what cmake/ReleaseStatic.cmake tells the compiler of the profile' : FIX}`,
  );
  return 1;
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/release/profile-fit.ts <build tree>',
    about: 'The share of the hot functions that find their counts in the profile of a build.',
    args: [1, 1],
  });
  try {
    // Whole: the compiler and llvm-profdata run in the build tree.
    process.exit(await main(resolve(args[0] as string)));
  } catch (error) {
    if (!(error instanceof ToolError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
