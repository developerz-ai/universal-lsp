/**
 * An `expect(promise).rejects` or `.resolves` is itself a promise. Not awaited,
 * the test can end before it settles: a failed assertion is lost, or a
 * `finally` disposes the fixture while the promise still reads it, and the test
 * fails on ENOENT one run in a few (scripts/lib/tidy-db.test.ts did).
 *
 * SCANNED: *.test.ts under scripts/ and bench/, its strings, templates, regexes and
 * comments blanked first. An assertion counts as awaited when the `expect(` that
 * starts it is preceded by `await` or `return`, or stands in the arguments of a
 * `Promise.all(` that is. Not `Promise.allSettled(`: it fulfils when the
 * assertion rejects, so the failure is lost all the same.
 *
 * Fix: `await expect(...).rejects.toThrow(...)` in an async test.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCANS = ['scripts/**/*.test.ts', 'bench/**/*.test.ts'];
const AWAITED = /\b(await|return)\s*$/;

/** 1-based lines of every `expect(` whose chain reaches `.rejects`/`.resolves` unawaited. */
export function unawaited(source: string): number[] {
  const text = code(source);
  const lines: number[] = [];
  for (const match of text.matchAll(/\bexpect\(/g)) {
    const at = match.index ?? 0;
    const end = chainEnd(text, at + match[0].length);
    if (!/^\)\s*\.\s*(rejects|resolves)\b/.test(text.slice(end))) continue;
    if (awaited(text, at)) continue;
    lines.push(text.slice(0, at).split('\n').length);
  }
  return lines;
}

/** Whether the expression at `at` is awaited or returned, itself or by a Promise.all around it. */
function awaited(text: string, at: number): boolean {
  if (AWAITED.test(text.slice(Math.max(0, at - 16), at))) return true;
  let open = enclosing(text, at);
  if (text[open] === '[') open = enclosing(text, open);
  if (text[open] !== '(') return false;
  const call = /\bPromise\s*\.\s*all\s*$/.exec(text.slice(Math.max(0, open - 64), open));
  return call !== null && awaited(text, open - call[0].length);
}

/** The index of the bracket that opens around `at`, or -1. */
function enclosing(text: string, at: number): number {
  let depth = 0;
  for (let i = at - 1; i >= 0; i--) {
    const c = text[i] as string;
    if (')]}'.includes(c)) depth++;
    else if ('([{'.includes(c) && depth-- === 0) return i;
  }
  return -1;
}

/** The index of the `)` closing the `expect(` whose argument starts at `from`. */
function chainEnd(text: string, from: number): number {
  let depth = 1;
  for (let i = from; i < text.length; i++) {
    const c = text[i];
    if (c === '(') depth++;
    else if (c === ')' && --depth === 0) return i;
  }
  return text.length;
}

/**
 * `source` with every string, template, regex and comment blanked to spaces, newlines kept: what
 * is left is code, so a quoted bracket or an assertion in prose is not read as one. A template's
 * `${...}` is blanked too: an assertion there is not checked.
 */
export function code(source: string): string {
  const out = [...source];
  scan(source, 0, out);
  return out.join('');
}

/**
 * Reads code from `i`, blanking each literal and comment in `out` when given. In a template's
 * `${` (no `out`) it stops past the `}` that closes it, and returns that index.
 */
function scan(s: string, i: number, out?: string[]): number {
  let before = ''; // the code just before, spaces collapsed: tells a regex's `/` from a division
  let depth = 0;
  while (i < s.length) {
    const end = literalEnd(s, i, before);
    if (end > i) {
      if (!s.startsWith('//', i) && !s.startsWith('/*', i)) before = 'x'; // a value
      if (out) for (; i < end; i++) if (out[i] !== '\n') out[i] = ' ';
      i = end;
      continue;
    }
    const c = /\s/.test(s[i] as string) ? ' ' : (s[i] as string);
    if (!out && c === '}' && depth-- === 0) return i + 1;
    if (c === '{') depth++;
    if (c !== ' ' || !before.endsWith(' ')) before = (before + c).slice(-8);
    i++;
  }
  return s.length;
}

/** Where the literal or comment starting at `i` ends, or `i` when none starts there. */
function literalEnd(s: string, i: number, before: string): number {
  const c = s[i];
  if (s.startsWith('//', i)) return lineEnd(s, i);
  if (s.startsWith('/*', i)) {
    const close = s.indexOf('*/', i + 2);
    return close < 0 ? s.length : close + 2;
  }
  if (c === '"' || c === "'") return quoted(s, i, c);
  if (c === '`') return templateEnd(s, i);
  // A `/` after a value divides; after an operator or a keyword it starts a regex.
  const value = /(?:[\w$)\]}]|\+\+|--) ?$/.test(before);
  const keyword = /\b(?:return|typeof|case|in|of|await|yield) ?$/.test(before);
  if (c === '/' && (!value || keyword)) return regexEnd(s, i);
  return i;
}

function lineEnd(s: string, i: number): number {
  const end = s.indexOf('\n', i);
  return end < 0 ? s.length : end;
}

/** The end of a string opened at `i`, its escapes skipped; a string stops at a newline. */
function quoted(s: string, i: number, quote: string): number {
  for (let j = i + 1; j < s.length; j++) {
    if (s[j] === '\\') j++;
    else if (s[j] === quote) return j + 1;
    else if (s[j] === '\n') return j;
  }
  return s.length;
}

/** The end of a template opened at `i`: its `${...}` may hold literals, templates included. */
function templateEnd(s: string, i: number): number {
  for (let j = i + 1; j < s.length; j++) {
    if (s[j] === '\\') j++;
    else if (s[j] === '`') return j + 1;
    else if (s.startsWith('${', j)) j = scan(s, j + 2) - 1; // the loop steps past its `}`
  }
  return s.length;
}

/** The end of a regex opened at `i`, its flags included: a `/` in a class `[...]` does not end it. */
function regexEnd(s: string, i: number): number {
  let inClass = false;
  for (let j = i + 1; j < s.length; j++) {
    const c = s[j];
    if (c === '\\') j++;
    else if (c === '\n') return j;
    else if (c === '[') inClass = true;
    else if (c === ']') inClass = false;
    else if (c === '/' && !inClass) {
      let k = j + 1;
      while (/[a-z]/.test(s[k] ?? '')) k++;
      return k;
    }
  }
  return s.length;
}

export const name = 'awaited-rejects';
export const describe = 'expect(...).rejects / .resolves in a test is awaited';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const scan of SCANS) {
    for (const rel of tree.files(scan)) {
      if (rel.includes('node_modules/')) continue;
      for (const line of unawaited(tree.text(rel))) {
        findings.push({
          file: rel,
          line,
          message:
            'expect(...).rejects/.resolves is a promise nothing awaits: the test can end before it ' +
            'settles. Write `await expect(...)` in an async test. Guard: scripts/lint/awaited-rejects.ts',
        });
      }
    }
  }
  return findings;
}
