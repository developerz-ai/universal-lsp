/**
 * An `expect(promise).rejects` or `.resolves` is itself a promise. Not awaited,
 * the test can end before it settles: a failed assertion is lost, or a
 * `finally` disposes the fixture while the promise still reads it, and the test
 * fails on ENOENT one run in a few (scripts/lib/tidy-db.test.ts did).
 *
 * SCANNED: *.test.ts under scripts/ and bench/. An assertion counts as awaited
 * when the `expect(` that starts it is preceded by `await` or `return`.
 *
 * Fix: `await expect(...).rejects.toThrow(...)` in an async test.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

const SCANS = ['scripts/**/*.test.ts', 'bench/**/*.test.ts'];

/** 1-based lines of every `expect(` whose chain reaches `.rejects`/`.resolves` unawaited. */
export function unawaited(text: string): number[] {
  const lines: number[] = [];
  for (const match of text.matchAll(/\bexpect\(/g)) {
    const at = match.index ?? 0;
    const end = chainEnd(text, at + match[0].length);
    if (!/^\)\s*\.\s*(rejects|resolves)\b/.test(text.slice(end))) continue;
    const before = text.slice(Math.max(0, at - 16), at);
    if (/\b(await|return)\s*$/.test(before)) continue;
    lines.push(text.slice(0, at).split('\n').length);
  }
  return lines;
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

export const name = 'awaited-rejects';
export const describe = 'expect(...).rejects / .resolves in a test is awaited';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for (const scan of SCANS) {
    for await (const rel of new Glob(scan).scan({ cwd: root })) {
      if (rel.includes('node_modules/')) continue;
      for (const line of unawaited(await Bun.file(`${root}/${rel}`).text())) {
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
