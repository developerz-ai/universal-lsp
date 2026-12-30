#!/usr/bin/env bun
/**
 * bin/dev parse: does the compiler read these files? Each source goes through the compiler of the
 * dev build with its flags and -fsyntax-only: seconds a file, where a build on a runner takes a
 * quarter of an hour. Nothing is built, linked or written, and no turn is taken.
 *
 * A worktree that never built reads with the flags of one that did (scripts/lib/dev-database.ts),
 * a source no build knows yet with those of its directory. A header is read through a source that
 * includes it, its own first: which ones do the text suggests, and that it was read the compiler says.
 * Of a header that is gone, a source that still includes it is read.
 *
 * Where that compiler is not clang and clang is here, it reads each source too: what is released is
 * built with it, and it refuses other things (a parameter that hides a field is no -Wshadow to gcc).
 *
 * What only a build shows: a missing symbol, a warning of the optimizer, and the other sources
 * that include a changed header. Their number is printed.
 */
import { existsSync, readFileSync } from 'node:fs';
import { basename, dirname, extname, relative, resolve } from 'node:path';

import { cli, usageExit } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import type { CompileCommand } from './lib/compile-commands.ts';
import { DevDatabaseError, devDatabase } from './lib/dev-database.ts';
import { changedFiles, filesAt, REPO_ROOT, UNKNOWN_BASE, workingTreeFiles } from './lib/git.ts';
import { includersOf, reachedFrom } from './lib/includers.ts';
import { dim, fail, ok, step, warn } from './lib/log.ts';
import { planWorkers } from './lib/mem-budget.ts';
import { filesRead, withPathsOf } from './lib/parse-flags.ts';
import { runPool } from './lib/pool.ts';
import { repoPaths } from './lib/repo-paths.ts';
import { scratchDir } from './lib/scratch.ts';
import { pchFree, readingFlags, standIn } from './lib/tidy-db.ts';

const USAGE = {
  usage: 'bin/dev parse [files...]',
  about:
    'Reads C++ files with the compiler and the flags of the dev build and builds nothing: the given\n' +
    'ones, or what differs from origin/main. A header is read through one source that includes it.',
  args: [0, Number.POSITIVE_INFINITY] as [number, number],
};
/** Of one file's errors; the first ones are the cause. */
const LINES = 60;
const BASE = 'origin/main';

/** Clang takes the flags of gcc, but for warnings that it has no word for. */
const CLANG = ['clang++', '-Wno-unknown-warning-option', '-Wno-unused-command-line-argument'];

const { args } = cli(USAGE);
// bin/dev goes to the checkout's root; BIN_DEV_CWD is where it was typed.
const named = repoPaths(args, REPO_ROOT, process.env.BIN_DEV_CWD ?? REPO_ROOT);
const isSource = (file: string) => /\.(?:cc|cpp)$/.test(file);
const isCpp = (file: string) => /\.(?:cc|cpp|h|hpp)$/.test(file);
const exists = (file: string) => existsSync(`${REPO_ROOT}/${file}`);
const odd = named.find((file) => !isCpp(file) || !exists(file));
if (odd !== undefined)
  usageExit(`${odd} is ${exists(odd) ? 'no .cc, .cpp, .h or .hpp' : 'not there'}`, USAGE.usage);

async function changed(): Promise<string[]> {
  const files = await changedFiles(BASE);
  if (files.includes(UNKNOWN_BASE))
    usageExit(`${BASE} is not known here: name the files`, USAGE.usage);
  return files.filter((file) => isCpp(file) && (exists(file) || !isSource(file)));
}
const wanted = named.length > 0 ? [...new Set(named)] : await changed();
if (wanted.length === 0) {
  ok(`no C++ file here differs from ${BASE}: nothing to parse`);
  process.exit(0);
}

const database = await devDatabase(REPO_ROOT).catch((error: unknown) => {
  if (!(error instanceof DevDatabaseError)) throw error;
  fail(error.message);
  process.exit(1);
});
/** What the dev build compiles, by its path here. */
const compiled = new Map<string, CompileCommand>();
for (const entry of database.commands) {
  const file = relative(REPO_ROOT, resolve(entry.directory, entry.file));
  if (isSource(file) && !/^(?:\.\.|build)\//.test(file) && !compiled.has(file) && exists(file))
    compiled.set(file, entry);
}
if (compiled.size === 0) {
  fail(`the compile database of ${database.from} has no source of this repository`);
  process.exit(1);
}
const beside = (file: string) =>
  [...compiled].filter(([other]) => dirname(other) === dirname(file)).map(([, entry]) => entry);

/** The command that reads `file`: its own, else its neighbours'. */
function flagsOf(file: string): { flags: string[]; directory: string } {
  const own = compiled.get(file);
  const like = own ?? compiled.get(standIn(file, [...compiled.keys()]) as string);
  const { directory } = like as CompileCommand;
  const flags = pchFree(readingFlags(like as CompileCommand));
  return {
    flags: own ? flags : withPathsOf(flags, beside(file).map(readingFlags)),
    directory,
  };
}

const unknown = wanted.filter((file) => isSource(file) && !compiled.has(file));
const onMain = await filesAt(BASE, unknown);
/** Another system's, a fuzzer, a language sample: on main, and not what this build is made of. */
const neverBuilt = new Set(unknown.filter((file) => onMain(file) !== undefined));

/** Whether clang is another compiler than that of the dev build, and here. */
const clang =
  Bun.which('clang++') !== null &&
  !basename(flagsOf([...compiled.keys()][0] as string).flags[0] as string).startsWith('clang');

using scratch = scratchDir('ulsp-parse-');
const notRead: string[] = [];
const failed: string[] = [];

/** Runs the compiler over `input`; the files it read. */
async function parse(file: string, input = [`${REPO_ROOT}/${file}`]): Promise<Set<string>> {
  const { flags, directory } = flagsOf(file);
  const at = Date.now();
  const rule = `${scratch.dir}/${Bun.hash(file)}.d`;
  const argv = [...flags, '-fsyntax-only', '-MMD', '-MF', rule, ...input];
  let { code, stderr } = await run(argv, directory);
  let by = '';
  if (code === 0 && clang) {
    const [, ...rest] = flags;
    ({ code, stderr } = await run([...CLANG, ...rest, '-fsyntax-only', ...input], directory));
    by = code === 0 ? '' : ', refused by clang, which builds the release';
  }
  const secs = `${((Date.now() - at) / 1000).toFixed(1)}s`;
  const how = neverBuilt.has(file)
    ? ', which the dev build does not compile'
    : compiled.has(file) || !isSource(file)
      ? ''
      : ', with the flags of its directory';
  if (code === 0) ok(`${file} ${dim(secs + how)}`);
  else {
    failed.push(file);
    fail(`${file} ${dim(secs + how + by)}`);
  }
  const lines = stderr.replaceAll(`${REPO_ROOT}/`, '').trimEnd().split('\n');
  if (stderr.trim() !== '') console.error(lines.slice(0, LINES).join('\n'));
  if (lines.length > LINES) console.error(`   … ${lines.length - LINES} more lines`);
  // The files it read, those of the system left out. None where it did not get that far.
  const read = existsSync(rule) ? filesRead(readFileSync(rule, 'utf8'), directory) : [];
  return new Set(read.map((path) => relative(REPO_ROOT, path)));
}

const sources = wanted.filter((file) => {
  if (!isSource(file)) return false;
  if (named.length > 0 || compiled.has(file)) return true;
  const why = neverBuilt.has(file)
    ? 'the dev build does not compile it'
    : beside(file).length === 0
      ? 'the dev build compiles nothing beside it'
      : undefined;
  if (why !== undefined) notRead.push(`${file}: ${why}`);
  return why === undefined;
});
const headers = wanted.filter((file) => !isSource(file));

const jobs = planWorkers().build;
const theirs = relative(REPO_ROOT, database.from);
step(
  `parsing ${sources.length} source(s) and ${headers.length} header(s), -j${jobs}` +
    dim(theirs === '' ? '' : `, with the flags of ${theirs}/build/dev`),
);
const began = Date.now();
/** Each source that was read, with what it reads. */
const read = new Map<string, Set<string>>();
const parseAll = (files: string[]) =>
  runPool(files, jobs, async (file) => void read.set(file, await parse(file)));
await parseAll(sources);

if (headers.length > 0) {
  const there = (await workingTreeFiles()).filter(
    (f) => /\.(?:cc|cpp|h|hpp|inc|inl)$/.test(f) && exists(f),
  );
  const includers = includersOf([...new Set([...there, ...headers])], (file) =>
    exists(file) ? readFileSync(`${REPO_ROOT}/${file}`, 'utf8') : '',
  );
  const reached = new Map(
    headers.map((header) => [
      header,
      reachedFrom(header, includers).map((ring) => ring.filter((file) => compiled.has(file))),
    ]),
  );
  /** The source that read `header`, one that the compiler refused before any other. */
  const through = (header: string) => {
    const readers = [...read].flatMap(([source, files]) => (files.has(header) ? [source] : []));
    return readers.find((source) => failed.includes(source)) ?? readers[0];
  };
  const nearest = new Map(
    headers.map((header) => {
      const ring = reached.get(header)?.find((files) => files.length > 0);
      return [header, ring && standIn(header, ring)];
    }),
  );
  const asked = [...nearest].flatMap(([header, source]) => {
    if (source === undefined) return [];
    // Its own source, which defines what it declares, also where a changed one has read it.
    const own = basename(source, extname(source)) === basename(header, extname(header));
    return own || through(header) === undefined ? [source] : [];
  });
  await parseAll([...new Set(asked)].filter((source) => !read.has(source)));
  for (const header of headers) {
    const gone = !exists(header);
    const source = gone ? nearest.get(header) : through(header);
    const others =
      reached
        .get(header)
        ?.flat()
        .filter((file) => file !== source).length ?? 0;
    if (source !== undefined) {
      const by = `${source}${gone ? ' includes it' : ''}; ${others} other source(s) include it`;
      const how = dim(gone ? `is gone, and ${by}` : `through ${by}`);
      (failed.includes(source) ? fail : ok)(`${header} ${how}`);
    } else if (gone) {
      const by = [...(includers.get(header) ?? [])].join(' ');
      if (by === '') ok(`${header} ${dim('is gone, and nothing includes it')}`);
      else notRead.push(`${header}: gone, and no source of the dev build reads ${by}`);
    } else if (named.length === 0 && others === 0)
      notRead.push(`${header}: no source of the dev build includes it`);
    // By itself, as text of an empty source: as a main file `#pragma once` is an error in it.
    else await parse(header, ['-include', `${REPO_ROOT}/${header}`, '-x', 'c++', '/dev/null']);
  }
}

if (notRead.length > 0)
  warn(`NOT PARSED:\n   ${notRead.join('\n   ')}\n   By name they are: bin/dev parse <file>`);
const total = dim(`${((Date.now() - began) / 1000).toFixed(1)}s`);
if (failed.length > 0) {
  fail(`${failed.length} file(s) the compiler does not take: ${failed.join(' ')} ${total}`);
  process.exit(1);
}
ok(`${wanted.length - notRead.length} file(s) checked ${total}`);
