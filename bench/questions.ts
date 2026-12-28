// The functions of a project that a bench can ask about, read from its source by neither tool.
import { spawnSync } from 'node:child_process';
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import { codeOnly } from './code_only.ts';
import { type Call, readTypeScript } from './typescript_code.ts';

/** A function's definition: the match ends with its name. */
export const DEFINITION = /\b(?:func|function|fun|fn|def)\s+(?:\([^)]*\)\s*)?(?:[\w<>?]+\.)?(\w+)/g;
/** A call. Where a line break ends the statement, the parenthesis is on the name's line. */
const CALL = /(\.?)\b([A-Za-z]\w{5,})(?:<[^()]*>)?[ \t]*\(/g;
const CALL_RUST = /(\.?)\b([A-Za-z]\w{5,})\s*(?:::\s*<[^()]*>\s*)?\(/g;
/** A name of more than one word. */
export const WORDS = /[a-z][A-Z]|[a-z]_[a-z]/;

/** A file's code, and every call in it. */
export function readCode(text: string, path: string): { code: string; calls: Call[] } {
  if (/\.tsx?$/.test(path)) return readTypeScript(text, path);
  const code = codeOnly(text, path);
  const found = code.matchAll(path.endsWith('.rs') ? CALL_RUST : CALL);
  const calls = [...found].map(({ 1: dot = '', 2: name = '', index }) => {
    return { name, at: index + dot.length, dot: dot !== '' };
  });
  return { code, calls };
}

/** The text of every file git tracks in a checkout with one of a language's endings. */
export function readSources(checkout: string, ext: RegExp): Map<string, string> {
  const { status, error, stdout, stderr } = spawnSync('git', ['-C', checkout, 'ls-files'], {
    encoding: 'utf8',
    maxBuffer: 1 << 26,
  });
  if (status !== 0) throw new Error(`git ls-files in ${checkout}: ${error?.message ?? stderr}`);
  const paths = stdout.split('\n').filter((path) => ext.test(path));
  if (paths.length === 0) throw new Error(`no file of ${checkout} has a name like ${ext}`);
  return new Map(paths.map((path) => [path, readFileSync(join(checkout, path), 'utf8')]));
}

/** Every function defined exactly once, by name, and the files that call it. */
export function definedOnce(sources: ReadonlyMap<string, string>): Map<string, Set<string>> {
  const defined = new Map<string, number>();
  const called = new Map<string, Set<string>>();
  for (const [path, text] of sources) {
    const { code, calls } = readCode(text, path);
    const names = new Set<number>();
    for (const m of code.matchAll(DEFINITION)) {
      const name = m[1] ?? '';
      defined.set(name, (defined.get(name) ?? 0) + 1);
      names.add(m.index + m[0].length - name.length);
    }
    for (const { name, at } of calls)
      if (!names.has(at)) called.set(name, (called.get(name) ?? new Set()).add(path));
  }
  const once = [...defined].filter(([, times]) => times === 1).map(([name]) => name);
  return new Map(once.sort().map((name) => [name, called.get(name) ?? new Set()]));
}
