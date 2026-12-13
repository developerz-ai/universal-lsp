/**
 * While any pinned grammar ships the old tree-sitter `array.h`, both grammar
 * targets in cmake/Grammars.cmake must be compiled -fno-strict-aliasing.
 *
 * WHY THIS IS MECHANICAL: the old header's macros cast `Array(T) *` to `Array *`
 * and write `contents` through the cast — a strict-aliasing violation. GCC -O2
 * then keeps a stale `contents` across the realloc in `array_push`, and the
 * scanner writes into freed memory (#95: the Haskell scanner, release builds
 * only; the -O0 dev and asan suites stayed green). Nothing in a diff that drops
 * the flag, or pins one more old header after the flag is gone, looks wrong.
 *
 * Scanned: `<src>/tree_sitter/array.h` of every grammar language in
 * third_party/manifest.json, read from the fetched archive CMake compiles
 * (cmake/ThirdParty.cmake: `${CPM_SOURCE_CACHE}/<row>/<sha256>`), and the two
 * `target_compile_options` calls in cmake/Grammars.cmake.
 *
 * FAILS CLOSED: a grammar archive missing from every candidate cache is a
 * finding, never a pass — an unread header cannot prove the flag unnecessary.
 */
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { homedir } from 'node:os';
import { isAbsolute, join, resolve } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { type Dependency, licensePath, loadManifest, MANIFEST } from '../vendor/manifest.ts';

export const name = 'grammar-array-aliasing';
export const describe =
  'grammars with the old aliasing array.h are built -fno-strict-aliasing (parser + scanner)';

const CMAKE = 'cmake/Grammars.cmake';
/** The cast only the old header contains; the fixed one passes the fields instead. */
const OLD_CAST = '(Array *)';
const FLAG = '-fno-strict-aliasing';
/** CMake target name → what it compiles. */
const TARGETS = { 'ts_grammar_${id}': 'parser.c', 'ts_grammar_${id}_scanner': 'scanner.c' };

type Env = Record<string, string | undefined>;

function hasFlag(cmake: string, target: string): boolean {
  const code = cmake.replace(/#.*$/gm, '');
  const calls = code.matchAll(/target_compile_options\(\s*(\S+)\s([^)]*)\)/g);
  return [...calls].some(([, t, options]) => t === target && options?.includes(FLAG));
}

/**
 * Every place a configure may have put the archives: the CPM_SOURCE_CACHE each
 * build tree under build/ recorded, then cmake/GetCPM.cmake's default resolution
 * ($CPM_SOURCE_CACHE, $XDG_CACHE_HOME/CPM, ~/.cache/CPM).
 */
export function cpmCaches(root: string, env: Env): string[] {
  const caches: string[] = [];
  const build = join(root, 'build');
  if (existsSync(build)) {
    for (const tree of readdirSync(build).sort()) {
      const cache = join(build, tree, 'CMakeCache.txt');
      if (!existsSync(cache)) continue;
      const text = readFileSync(cache, 'utf8');
      const path = /^CPM_SOURCE_CACHE:PATH=(.+)$/m.exec(text)?.[1]?.trim();
      if (path) caches.push(path);
    }
  }
  const home = env.HOME ?? env.USERPROFILE ?? homedir();
  const fromEnv = env.CPM_SOURCE_CACHE
    ? env.CPM_SOURCE_CACHE.replace(/^~(?=\/|$)/, home)
    : env.XDG_CACHE_HOME
      ? join(env.XDG_CACHE_HOME, 'CPM')
      : join(home, '.cache', 'CPM');
  caches.push(isAbsolute(fromEnv) ? fromEnv : resolve(root, fromEnv));
  return [...new Set(caches)];
}

/** The extracted archive of `dep`, complete (its license file present), or null. */
function fetched(dep: Dependency, caches: string[]): string | null {
  const marker = licensePath(dep) ?? '';
  for (const cache of caches) {
    const dir = join(cache, dep.name.toLowerCase(), dep.sha256);
    if (existsSync(join(dir, marker))) return dir;
  }
  return null;
}

/** The pinned grammars no cache holds: `bin/check` fetches them before it reads one. */
export async function unfetchedGrammars(root = REPO_ROOT, env: Env = process.env) {
  const caches = cpmCaches(root, env);
  return (await grammarRows(root)).filter((dep) => fetched(dep, caches) === null);
}

const grammarRows = async (root: string) =>
  (await loadManifest(root)).dependencies.filter((d) => d.languages?.length);

export async function run(root: string = REPO_ROOT, env: Env = process.env): Promise<Finding[]> {
  const caches = cpmCaches(root, env);
  const missing = await unfetchedGrammars(root, env);
  if (missing.length > 0) {
    // One finding: an empty cache is one problem with one fix, not one per grammar.
    const others = missing.length > 1 ? ` and ${missing.length - 1} more are` : ' is';
    return [
      {
        file: MANIFEST,
        line: 1,
        message:
          `grammar row '${missing[0]?.name}'${others} not fetched in any CPM cache ` +
          `(${caches.join(', ')}), so no tree_sitter/array.h can be checked for the ` +
          `\`${OLD_CAST}\` cast (#95). Fetch them: bin/dev deps (or cmake --preset dev), with ` +
          'the same CPM_SOURCE_CACHE. Guard: scripts/lint/grammar-array-aliasing.ts',
      },
    ];
  }
  const old: string[] = [];
  for (const dep of await grammarRows(root)) {
    const dir = fetched(dep, caches) ?? '';
    for (const lang of dep.languages ?? []) {
      const header = join(dir, lang.src, 'tree_sitter', 'array.h');
      if (existsSync(header) && (await Bun.file(header).text()).includes(OLD_CAST)) {
        old.push(`@${dep.name}/${lang.src}/tree_sitter/array.h`);
      }
    }
  }
  if (old.length === 0) return [];
  old.sort();

  const cmake = await Bun.file(join(root, CMAKE)).text();
  return Object.entries(TARGETS)
    .filter(([target]) => !hasFlag(cmake, target))
    .map(([target, source]) => ({
      file: CMAKE,
      line: 1,
      message:
        `target_compile_options(${target} …) lacks ${FLAG}, but ${old.length} pinned ` +
        `array.h still cast through \`${OLD_CAST}\` (first: ${old[0]}) — GCC -O2 miscompiles ` +
        `${source} into a use-after-realloc (#95). Restore the flag on that target, or re-pin ` +
        'every listed grammar to a release with the fixed array.h. ' +
        'Guard: scripts/lint/grammar-array-aliasing.ts',
    }));
}
