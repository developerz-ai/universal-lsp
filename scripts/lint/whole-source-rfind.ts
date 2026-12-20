/**
 * No substring `rfind` over a whole file's text. libc++ implements
 * `basic_string(_view)::rfind(substr, pos)` as a forward `find_end` over
 * [0, pos]: every call rescans the file from byte 0. Called once per call
 * site, a long line goes quadratic — 20,000 routes on one TypeScript line took
 * 49 s on macOS, where libstdc++ (every Linux build here) scans backward and
 * passes. Found in extract::bindings_into, fixed by keeping the
 * offset the receiver was read at.
 *
 * SCANNED: C/C++ under analysis/{src,include} and engine/{src,include},
 * comments dropped and literals blanked (a message naming a call is no call),
 * matched over the whole file so a split call counts.
 * A receiver is whole-file text when it is named so: `source`, `source_`,
 * `text`, `text_`, `content`, `contents`. A char-literal needle is allowed:
 * every standard library scans a single char backward.
 *
 * Fix: keep the offset where the thing was read, or rfind within a bounded
 * window (`source.substr(line_start, n).rfind(...)`).
 */
import { Glob } from 'bun';
import { cppCodeLines } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

const SCAN = '{analysis,engine}/{src,include}/**/*.{c,cc,cpp,h,hpp}';
const CHAR_NEEDLE = String.raw`(?:u8|[uUL])?'[^'\n]*'\s*[,)]`; // its contents blanked; `L'/'` too
const BANNED = new RegExp(
  // `(?=(\s*))\2` takes the blanks whole: no backtracking into them lets a
  // blank stand where the needle's quote should.
  String.raw`\b(source_?|text_?|contents?)\s*(?:\.|->)\s*rfind\s*\((?=(\s*))\2(?!${CHAR_NEEDLE})`,
  'g',
);

export const name = 'whole-source-rfind';
export const describe =
  'no substring rfind over whole-file text: libc++ scans it forward from byte 0';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const text = cppCodeLines(await Bun.file(`${root}/${rel}`).text(), 'blank').join('\n');
    for (const match of text.matchAll(BANNED)) {
      findings.push({
        file: rel,
        line: text.slice(0, match.index ?? 0).split('\n').length,
        message:
          `\`${match[1]}.rfind(<string>)\`: libc++ runs a substring rfind as a forward scan from ` +
          'the start of the text, so per-call-site use is quadratic on a long file (macOS only; ' +
          'libstdc++ scans backward and hides it). Keep the offset where the needle was read, or ' +
          'rfind within a bounded window. Guard: scripts/lint/whole-source-rfind.ts',
      });
    }
  }
  return findings;
}
