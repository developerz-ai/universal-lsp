/**
 * Nothing is released by hand: a file descriptor, a HANDLE, a C library's object,
 * heap memory or a mutex is owned by a type whose destructor releases it.
 *
 * WHY THIS IS MECHANICAL: a `close(fd)` at the end of a function is correct until
 * somebody adds an early return or a call that throws above it. The review sees the
 * new line, not the one it skips, and the leak shows up as "too many open files" in
 * a daemon that has been up for a week.
 *
 * SCANNED: the product's C++ (graph-lite/, engine/, analysis/, daemon/, cli/), not
 * tests or benchmarks. Comments are stripped. A lock is flagged when its result is
 * thrown away: `weak_ptr::lock()` returns the object, and a std::unique_lock
 * or std::shared_lock a scope around it declares may be unlocked and locked again.
 *
 * Fix: hold it in engine/core/handles.hpp's wrappers, graph-lite/src/owned.hpp's
 * Owned, a unique_ptr with a deleter, or std::scoped_lock. The line inside a new
 * wrapper goes into raw-release-allowlist.ts, with its reason.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';
import { ALLOWLIST, type Allowed } from './raw-release-allowlist.ts';

export const name = 'raw-release';
export const describe = 'handles, C objects, heap memory and mutexes are released by an owner';

const SCAN = '{graph-lite,engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';
const NOT_PRODUCT = /^graph-lite\/(?:bench|tests|third_party)\//;

/** Not a member (`x.close(`), another scope's name (`Foo::close(`) or a declaration (`void close(`). */
const FREE_CALL = String.raw`(?<![\w.>])(?<!\w::)(?<!\bvoid\s)(?:::|std::)?`;
const RELEASES: RegExp[] = [
  // With an argument: `close()` alone is a class closing itself.
  new RegExp(
    `${FREE_CALL}(close|closesocket|fclose|closedir|free|munmap|dlclose)\\s*\\(\\s*[^)\\s]`,
  ),
  /\b(CloseHandle|LocalFree|GlobalFree|HeapFree|FreeSid|FindClose|UnmapViewOfFile|RegCloseKey|FreeLibrary)\s*\(/,
  /\b(freeaddrinfo|acl_free|lua_close|sqlite3_close(?:_v2)?|sqlite3_finalize|ts_\w+_delete|pthread_mutex_(?:un)?lock)\s*\(/,
  /(?<!=\s*|operator\s*)\b(delete)\b(?:\s*\[\s*\])?\s+[\w*(:]/,
];
const LOCK = /^\s*(?:\(void\)\s*)?([\w.>-]+?)(?:\.|->)((?:un)?lock(?:_shared)?)\s*\(\s*\)\s*;/;
const LOCK_OWNER =
  /\bstd::(?:unique|shared)_lock(?:<[^;]*?>)?\s*[&(]?\s*(\w+)|\b(?:if|switch|while|for)\s*\(|\belse\b|[\n{}();]/g;

const NO_NAMES: ReadonlySet<string> = new Set();

/** A scope's lock names; a statement's are those its condition declares. */
type Scope = { names: string[]; statement: boolean };

/**
 * For each line, the std::unique_lock and std::shared_lock names the scopes around it declare.
 * One declared in a condition (`if (std::unique_lock l(m); ok)`) owns until its statement ends:
 * its `else` and an arm without braces included. Past the statement the name is out of scope,
 * so a use of it there is another object's of that name.
 */
function lockOwners(text: string): Array<ReadonlySet<string>> {
  const tokens = [...text.matchAll(LOCK_OWNER)];
  const scopes: Scope[] = [{ names: [], statement: false }];
  const around: boolean[][] = []; // the parentheses each scope stands in: a lambda's body
  // Each open parenthesis, true for a condition's; a parameter belongs to the body that follows.
  let [open, parameters, condition] = [[] as boolean[], [] as string[], [] as string[]];
  // Read only: most lines are under no lock, and share one empty set.
  const names = () =>
    scopes.some((scope) => scope.names.length > 0)
      ? new Set(scopes.flatMap((scope) => scope.names))
      : NO_NAMES;
  // The statements that end here: all of them, unless an `else` follows.
  const endStatements = (at: number) => {
    let next = at + 1;
    while (tokens[next]?.[0] === '\n') next++;
    if (tokens[next]?.[0] === 'else') return;
    while (scopes.length > 1 && scopes.at(-1)?.statement) scopes.pop();
  };
  const lines = [names()];
  for (const [at, [token, name]] of tokens.entries()) {
    if (name) {
      if (open.includes(true)) condition.push(name);
      else (open.length > 0 ? parameters : (scopes.at(-1) as Scope).names).push(name);
    } else if (token === '(') open.push(false);
    else if (token.endsWith('(')) open.push(true);
    else if (token === ')') {
      if (open.pop() && !open.includes(true) && condition.length > 0) {
        scopes.push({ names: condition, statement: true });
        condition = [];
      }
    } else if (token === '{') {
      scopes.push({ names: parameters, statement: false });
      around.push(open);
      [open, parameters] = [[], []];
    } else if (token === '}' && scopes.length > 1) {
      scopes.pop();
      open = around.pop() ?? [];
      if (open.length === 0) endStatements(at);
    } else if (token === ';' && open.length === 0) {
      parameters = [];
      endStatements(at);
    }
    // A declaration may span lines: each of them is a line all the same.
    if (token === '\n') lines.push(names());
    else if (token.includes('\n')) for (const _ of token.matchAll(/\n/g)) lines.push(names());
  }
  return lines;
}

/** The release on each line of `text` that no owner makes: its line number and its call. */
export function rawReleases(text: string): Array<{ line: number; call: string; code: string }> {
  const lines = stripComments(text);
  const codes = lines.map((raw) => raw.replace(/"(?:[^"\\]|\\.)*"|'(?:[^'\\]|\\.)'/g, '""'));
  // Few files lock by hand, and following the scopes is most of what a file costs here.
  const owners = codes.some((code) => LOCK.test(code)) ? lockOwners(codes.join('\n')) : [];
  return lines.flatMap((raw, at) => {
    const code = codes[at] as string;
    const lock = LOCK.exec(code);
    const call =
      RELEASES.map((pattern) => pattern.exec(code)?.[1]).find(Boolean) ??
      (lock && !owners[at]?.has(lock[1] as string) ? lock[2] : undefined);
    return call ? [{ line: at + 1, call, code: raw.trim() }] : [];
  });
}

export async function run(
  root: string = REPO_ROOT,
  allowlist: Allowed[] = ALLOWLIST,
): Promise<Finding[]> {
  const findings: Finding[] = [];
  const unused = new Set(allowlist);
  for (const file of [...new Glob(SCAN).scanSync({ cwd: root })].sort()) {
    if (NOT_PRODUCT.test(file)) continue;
    for (const { line, call, code } of rawReleases(await Bun.file(`${root}/${file}`).text())) {
      const allowed = [...unused].find((entry) => entry.file === file && entry.code === code);
      if (allowed) unused.delete(allowed);
      else
        findings.push({
          file,
          line,
          message:
            `\`${call}\` by hand: an early return or an exception above it leaks. Give the ` +
            'resource an owner (engine/core/handles.hpp, graph-lite/src/owned.hpp, a unique_ptr ' +
            'deleter, std::scoped_lock). Inside a wrapper, add the line to ' +
            'scripts/lint/raw-release-allowlist.ts with its reason.',
        });
    }
  }
  for (const { file, code } of unused)
    findings.push({
      file: 'scripts/lint/raw-release-allowlist.ts',
      line: 1,
      message: `allows \`${code}\` in ${file}, which has no such line any more. Delete the entry.`,
    });
  return findings;
}
