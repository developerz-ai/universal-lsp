/**
 * Every vendored external scanner that defines a callback with empty `()` must
 * be compiled with a generated prototype header: tree-sitter stores those
 * callbacks in prototyped function pointers (`void *(*create)(void)`), but an
 * empty parameter list is a different, unprototyped function type in C. clang's
 * -fsanitize=function reports "call through pointer to incorrect function type"
 * at the generated parser.c call site (the CMake scanner first did so under
 * Nightly QA). A declaration with a prototype in scope before the definition
 * makes the later `()` definition prototyped too, without editing the fetched
 * archive or changing the ABI.
 *
 * Scanned: `<src>/scanner.c` of each grammar language in third_party/manifest.json,
 * read from the fetched CPM archive CMake compiles (cmake/ThirdParty.cmake:
 * `${CPM_SOURCE_CACHE}/<row>/<sha256>`), plus the two seams that must wire the
 * fix in: cmake/Grammars.cmake (`ulsp_scanner_prototype_header` plus the scanner
 * target's `-include` of its output) and cmake/ScannerPrototypes.cmake (the
 * prototyped declarations the header generator writes).
 *
 * FAILS CLOSED: an archive missing from every candidate cache is a finding,
 * never a pass - an unread scanner.c cannot prove the header unnecessary.
 */
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { homedir } from 'node:os';
import { isAbsolute, join, resolve } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { type Dependency, licensePath, loadManifest, MANIFEST } from '../vendor/manifest.ts';

export const name = 'grammar-scanner-prototypes';
export const describe =
  'vendored scanners with () callbacks get generated prototypes (-include in the scanner target)';

const GRAMMARS = 'cmake/Grammars.cmake';
const PROTOTYPES = 'cmake/ScannerPrototypes.cmake';
const CALLBACKS = ['create', 'destroy', 'scan', 'serialize', 'deserialize', 'get_column'] as const;

type Env = Record<string, string | undefined>;

/** One fetched scanner.c with the manifest row it came from. */
interface ScannerArchive {
  dep: string;
  sha256: string;
  src: string;
  scanner: string;
}

/** The empty-parameter-list scanner definitions that need a preceding declaration. */
export function detect(scanner: string): string[] {
  const found = new Set<string>();
  for (const line of stripComments(scanner)) {
    const def =
      /^[ \t]*(?:(?:static|extern)\s+)*[A-Za-z_][\w\s*]*?\b(\w+_external_scanner_\w+)\s*\(\s*\)\s*\{/.exec(
        line,
      );
    if (def?.[1]) found.add(def[1]);
  }
  return [...found].sort();
}

/** Drops comment spans, keeping one output line per input line. */
function stripComments(text: string): string[] {
  const out: string[] = [];
  let inBlock = false;
  for (const raw of text.split('\n')) {
    let line = '';
    let i = 0;
    while (i < raw.length) {
      if (inBlock) {
        const end = raw.indexOf('*/', i);
        inBlock = end < 0;
        i = end < 0 ? raw.length : end + 2;
        continue;
      }
      if (raw.startsWith('//', i)) break;
      if (raw.startsWith('/*', i)) {
        inBlock = true;
        i += 2;
        continue;
      }
      line += raw[i];
      i += 1;
    }
    out.push(line);
  }
  return out;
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
      let text: string;
      try {
        text = readFileSync(cache, 'utf8');
      } catch {
        continue; // A stale/unreadable build tree is not a cache; fall back to the default.
      }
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

/**
 * The extracted archive of `dep`, complete (its license file present), or null.
 * CPM names the directory after the archive hash it saw, which can predate a
 * manifest pin change; accept a fetched tree whose license is present even when
 * the directory name is stale. An empty cache still fails closed.
 */
function fetched(dep: Dependency, caches: string[]): string | null {
  const name = dep.name.toLowerCase();
  const marker = licensePath(dep) ?? '';
  for (const cache of caches) {
    const root = join(cache, name);
    if (!existsSync(root)) continue;
    const pinned = join(root, dep.sha256);
    if (existsSync(join(pinned, marker))) return pinned;
    // A stale CPM extract can sit under the previous pin's hash.
    let entries: string[];
    try {
      entries = readdirSync(root);
    } catch {
      continue;
    }
    for (const entry of entries) {
      if (entry === 'cmake.lock' || entry === dep.sha256) continue;
      const dir = join(root, entry);
      if (existsSync(join(dir, marker))) return dir;
    }
  }
  return null;
}

/** Whether the scanner target forces the generated header via `-include`. */
function includesHeader(cmake: string): boolean {
  const code = cmake.replace(/#.*$/gm, '');
  const calls = code.matchAll(
    /target_compile_options\(\s*ts_grammar_\$\{id\}_scanner\s+([^)]*)\)/g,
  );
  return [...calls].some(([, options]) => /-include\s*;\s*\$\{_proto_header\}/.test(options ?? ''));
}

/** Whether the generator declares every callback the CMake ABI needs. */
function declaresCallbacks(prototypes: string): boolean {
  const code = prototypes.replace(/^[^\S\n]*#.*$/gm, '');
  return CALLBACKS.every((callback) => {
    const needle = `_external_scanner_${callback}`;
    const at = code.indexOf(needle);
    if (at < 0) return false;
    const after = code.slice(at + needle.length);
    return /^\s*\([^)]*\)/.test(after);
  });
}

/**
 * The scanner.c bodies the guard can actually read. Exported so the guard's test
 * can assert the real checkout has an unprototyped callback to guard against
 * before demanding zero findings from run().
 */
export async function scannerArchives(
  root: string = REPO_ROOT,
  env: Env = process.env,
): Promise<ScannerArchive[]> {
  const grammars = (await loadManifest(root)).dependencies.filter((d) => d.languages?.length);
  const caches = cpmCaches(root, env);
  const archives: ScannerArchive[] = [];
  for (const dep of grammars) {
    const dir = fetched(dep, caches);
    if (dir === null) continue;
    for (const lang of dep.languages ?? []) {
      const scanner = join(dir, lang.src, 'scanner.c');
      if (!existsSync(scanner)) continue;
      archives.push({
        dep: dep.name,
        sha256: dep.sha256,
        src: lang.src,
        scanner: await Bun.file(scanner).text(),
      });
    }
  }
  return archives;
}

export async function run(root: string = REPO_ROOT, env: Env = process.env): Promise<Finding[]> {
  const grammars = (await loadManifest(root)).dependencies.filter((d) => d.languages?.length);
  if (grammars.length === 0) return [];

  const caches = cpmCaches(root, env);
  const archives = await scannerArchives(root, env);
  const missing: Finding[] = [];
  const unprototyped: string[] = [];
  for (const dep of grammars) {
    if (fetched(dep, caches) === null) {
      missing.push({
        file: MANIFEST,
        line: 1,
        message:
          `grammar row '${dep.name}' (sha256 ${dep.sha256}) is not fetched in any CPM cache ` +
          `(${caches.join(', ')}), so its scanner.c cannot be checked for unprototyped ` +
          'callbacks. Fetch it: bin/dev deps (or cmake --preset dev), with the same ' +
          'CPM_SOURCE_CACHE. Guard: scripts/lint/grammar-scanner-prototypes.ts',
      });
    }
  }
  for (const archive of archives) {
    const callbacks = detect(archive.scanner);
    if (callbacks.length > 0) {
      unprototyped.push(`@${archive.dep}/${archive.src}/scanner.c: ${callbacks.join(', ')}`);
    }
  }
  if (missing.length > 0) return missing;
  if (unprototyped.length === 0) return [];
  unprototyped.sort();

  const [grammarsCmake, prototypesCmake] = await Promise.all([
    Bun.file(join(root, GRAMMARS)).text(),
    Bun.file(join(root, PROTOTYPES)).text(),
  ]);
  const wired =
    grammarsCmake.replace(/#.*$/gm, '').includes('ulsp_scanner_prototype_header(') &&
    includesHeader(grammarsCmake) &&
    declaresCallbacks(prototypesCmake);
  if (wired) return [];

  return [
    {
      file: GRAMMARS,
      line: 1,
      message:
        `${unprototyped.length} vendored scanner(s) define callbacks with empty (), which ` +
        'clang -fsanitize=function reports as calls through an incorrect function type ' +
        `(first: ${unprototyped[0]}). Every scanner OBJECT target must be compiled with ` +
        'the generated prototype header: call ulsp_scanner_prototype_header() and pass ' +
        '`-include;${_proto_header}` to target_compile_options(ts_grammar_${id}_scanner), ' +
        `with the declarations in ${PROTOTYPES}. ` +
        'Guard: scripts/lint/grammar-scanner-prototypes.ts',
    },
  ];
}
