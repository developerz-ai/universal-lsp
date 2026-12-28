#!/usr/bin/env bun
/**
 * Packs graph-lite as its release publishes it, then builds that archive as its users will:
 *
 *   bun run scripts/release/graph-lite-archive.ts [<archive.tar.gz>]
 *
 * Without a name the archive is thrown away once it has passed. Up to 0.2.6 the release built the
 * checkout and packed a list of its directories: the published archives had neither xxHash nor
 * the tests, so CMake refused every one of them, and a project that vendored the library was asked
 * for libraries of this repository. So all that is tracked goes in, and what is built is the
 * archive, unpacked where nothing of this repository is.
 */
import { cpSync, mkdirSync, utimesSync } from 'node:fs';
import { basename, dirname, join, resolve } from 'node:path';

import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT, trackedFiles } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';
import { scratchDir } from '../lib/scratch.ts';

const SUFFIX = '.tar.gz';
/** For who changes the library here; its links lead out of the archive. */
const KEPT_BACK = 'graph-lite/CLAUDE.md';
/** The C ABI's own test, which the project that vendors the library runs. */
const SMOKE = 'tests/graph-lite/c_abi_test.c';

/** What the library says to a project that has no C++ compiler for it. */
const NO_CXX = 'project(<name> LANGUAGES C CXX)';

const vendoring = (languages: string) => `cmake_minimum_required(VERSION 3.24)
project(vendoring LANGUAGES ${languages})
add_subdirectory(graph-lite)
add_executable(vendoring main.c smoke.c)
target_link_libraries(vendoring PRIVATE graph-lite::graph-lite)
`;
const MAIN = `int graph_lite_c_abi_smoke(void);
int main(void) { return graph_lite_c_abi_smoke(); }
`;

export class ArchiveError extends Error {}

/** Runs `argv` in `cwd`; throws an ArchiveError with all it printed when it fails. */
async function must(argv: string[], cwd: string): Promise<void> {
  const res = await run(argv, cwd);
  if (res.code !== 0)
    throw new ArchiveError(`\`${argv.join(' ')}\` exited ${res.code}:\n${res.stdout}${res.stderr}`);
}

/**
 * Writes `files` of graph-lite/ to `archive`, in one directory of the archive's name and all as of
 * `time`. The same bytes each time: a release that is run again compares them with what is public.
 */
export async function pack(archive: string, files: readonly string[], time: Date): Promise<void> {
  if (!archive.endsWith(SUFFIX)) throw new ArchiveError(`${archive} is no name of a ${SUFFIX}`);
  const name = basename(archive, SUFFIX);
  using scratch = scratchDir('graph-lite-pack-');
  const packed = files.map((file) => join(name, file.slice('graph-lite/'.length)));
  for (const [i, file] of files.entries()) {
    const to = join(scratch.dir, packed[i] as string);
    mkdirSync(dirname(to), { recursive: true });
    cpSync(join(REPO_ROOT, file), to);
    utimesSync(to, time, time);
  }
  mkdirSync(dirname(archive), { recursive: true });
  // By name and in this order: a directory is listed as the disk has it, with a time of its own.
  await must(['tar', '-czf', archive, '-C', scratch.dir, ...packed], REPO_ROOT);
}

/**
 * Builds `archive` on its own, tests and installs it; then vendored in a project of C. One that
 * enables no C++ is told so: the library cannot do that for the project around it.
 */
export async function buildAsUser(archive: string): Promise<void> {
  using scratch = scratchDir('graph-lite-archive-');
  const at = scratch.dir;
  await must(['tar', '-xzf', archive, '-C', at], at);
  const source = join(at, basename(archive, SUFFIX));
  const build = async (from: string, to: string, ...options: string[]) => {
    const release = ['-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release', ...options];
    await must(['cmake', '-S', from, '-B', to, ...release], at);
    await must(['cmake', '--build', to], at);
  };

  const alone = join(at, 'alone');
  await build(source, alone);
  await must(['ctest', '--test-dir', alone, '--output-on-failure', '--no-tests=error'], at);
  await must(['cmake', '--install', alone, '--prefix', join(at, 'installed')], at);

  const project = join(at, 'project');
  cpSync(source, join(project, 'graph-lite'), { recursive: true });
  await Bun.write(join(project, 'CMakeLists.txt'), vendoring('C CXX'));
  await Bun.write(join(project, 'main.c'), MAIN);
  cpSync(join(REPO_ROOT, SMOKE), join(project, 'smoke.c'));
  const vendored = join(at, 'vendored');
  await build(project, vendored, '-DGRAPH_LITE_LIBRARY_TYPE=STATIC');
  await must([join(vendored, 'vendoring')], at);

  await Bun.write(join(project, 'CMakeLists.txt'), vendoring('C'));
  const refused = await run(['cmake', '-S', project, '-B', join(at, 'c-only')], at);
  if (refused.code === 0 || !refused.stderr.includes(NO_CXX))
    throw new ArchiveError(`a project of C alone is not told "${NO_CXX}":\n${refused.stderr}`);
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/release/graph-lite-archive.ts [<archive.tar.gz>]',
    about: 'Pack graph-lite as its release publishes it, and build that archive as its users will.',
    args: [0, 1],
  });
  try {
    using scratch = scratchDir('graph-lite-release-');
    const archive = resolve(args[0] ?? join(scratch.dir, 'graph-lite.tar.gz'));
    const files = (await trackedFiles(['graph-lite'])).filter((file) => file !== KEPT_BACK);
    const commit = await run(['git', 'log', '-1', '--format=%ct'], REPO_ROOT);
    if (commit.code !== 0) throw new ArchiveError(`git log: ${commit.stderr}`);
    await pack(archive, files, new Date(Number(commit.stdout) * 1000));
    await buildAsUser(archive);
    ok(`graph-lite's archive (${files.length} files) builds on its own, and vendored`);
  } catch (error) {
    if (!(error instanceof ArchiveError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
