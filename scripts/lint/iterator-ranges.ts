/**
 * What an algorithm finds in one range is compared with the end of that range, not of
 * another: `std::ranges::find(all.subspan(1), x) != all.end()` compares iterators of two
 * spans, which is undefined. In libstdc++ and libc++ a span's iterator is as good as a
 * pointer and the two ends are one address, so it works, under the sanitizers too. The MSVC
 * STL's iterator knows its span, and a debug build stops there: "cannot compare incompatible
 * span iterators for equality". The same of a string_view.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, graph-lite/, daemon/, cli/ and tests/,
 * comments and literals blanked: a search written in the comparison, and one held by an
 * `auto` that is compared further down in the function. By how a range is written: one under
 * two names is reported too, and wants one name.
 *
 * Fix: name the part, and ask that for both.
 *
 * And a place is not asked for by moving an iterator there: `at == all.begin() + 1` moves the
 * begin of an empty vector, which is null. GCC's build answers as meant; UBSan and a debug
 * build on Windows stop. The sizes say the same: `all.size() - rest.size() == 1`.
 */
import { Glob } from 'bun';

import { cppCodeLines } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

const SCAN = '{engine,analysis,graph-lite,daemon,cli,tests}/**/*.{cpp,h,hpp}';
const SEARCH =
  /std::(?:ranges::)?(?:find\w*|adjacent_find|search\w*|(?:lower|upper)_bound|partition_point|(?:max|min)_element)\s*\(/g;
/** An operand up to its `.end()`: names, and calls and subscripts of one level in them. */
const RANGE = String.raw`(?:[\w:.]|->|\([^()]*\)|\[[^[\]]*\])+?`;
const END = String.raw`(\.|->)c?r?end\(\)`;
const COMPARED = new RegExp(String.raw`^\s*[=!]=\s*(${RANGE})${END}`);
const COMPARED_BEFORE = new RegExp(String.raw`(${RANGE})${END}\s*[=!]=\s*$`);

/** `== all.begin() + 1`, and the other way round. A computed step is mostly held to the size. */
const MOVED = String.raw`(${RANGE})(\.|->)c?r?(?:begin|end)\(\)\s*[-+]\s*\d+`;
/** What every such move holds: cheap to look for, where the whole of it is not. */
const MOVES = /(?:begin|end)\(\)\s*[-+]\s*\d/;
const MOVED_TO_COMPARE = [
  new RegExp(String.raw`[=!]=\s*${MOVED}`, 'g'),
  new RegExp(String.raw`${MOVED}\s*[=!]=`, 'g'),
];

export const name = 'iterator-ranges';
export const describe =
  "what is found in a range is compared with that range's end, and no iterator is moved for it";

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const code = cppCodeLines(await Bun.file(`${root}/${rel}`).text(), 'blank').join('\n');
    for (const { at, searched, ended } of mixed(code)) {
      findings.push({
        file: rel,
        line: code.slice(0, at).split('\n').length,
        message:
          `searches \`${searched}\` and compares with the end of \`${ended}\`: undefined, and ` +
          'a debug build on Windows stops there. Name the range once and use it for both. ' +
          'Guard: scripts/lint/iterator-ranges.ts',
      });
    }
    if (!MOVES.test(code)) continue;
    for (const match of MOVED_TO_COMPARE.flatMap((moved) => [...code.matchAll(moved)])) {
      findings.push({
        file: rel,
        line: code.slice(0, match.index).split('\n').length,
        message:
          `moves an iterator of \`${plain(match[1] as string)}\` to compare it: undefined where ` +
          'that is empty, and the sanitizers and a debug build on Windows stop there. Compare ' +
          'sizes. Guard: scripts/lint/iterator-ranges.ts',
      });
    }
  }
  return findings;
}

function* mixed(code: string): Generator<{ at: number; searched: string; ended: string }> {
  for (const search of code.matchAll(SEARCH)) {
    const at = search.index;
    const [args, close] = argumentsAt(code, at + search[0].length);
    const searched = rangeOf(args);
    if (searched === undefined) continue;
    const before = code.slice(0, at);
    const held = /\bauto\s*(?:const\s*)?(\w+)\s*=\s*$/.exec(before)?.[1];
    const ends =
      held === undefined
        ? [COMPARED.exec(code.slice(close + 1)), COMPARED_BEFORE.exec(before.slice(-200))]
        : endsOf(held, code.slice(close + 1));
    const ended = ends.map(ofEnd).find((range) => range !== undefined && range !== searched);
    if (ended !== undefined) yield { at, searched, ended };
  }
}

/** The range of a search: its first argument, or what the iterators it starts from are of. */
function rangeOf(args: string[]): string | undefined {
  const [first, second] = args.map(plain);
  const last = ofEnd(new RegExp(`^(.+?)${END}$`).exec(second ?? ''));
  if (last !== undefined) return last;
  return /(?:begin|end)\(|^std::(?:next|prev)\(/.test(first ?? '') ? undefined : first;
}

/** What `held` is compared with the end of, before its function ends or another has its name. */
function endsOf(held: string, after: string): RegExpExecArray[] {
  const scope = after.split(new RegExp(String.raw`\n\}|\bauto\b[^;=]*\b${held}\b`), 1)[0] ?? '';
  const compared = new RegExp(String.raw`\b${held}\s*[=!]=\s*(${RANGE})${END}`, 'g');
  return [...scope.matchAll(compared)];
}

/** The range whose end was matched: `each->end()` is the end of `*each`. */
const ofEnd = (match: RegExpExecArray | null): string | undefined =>
  match === null ? undefined : `${match[2] === '->' ? '*' : ''}${plain(match[1] as string)}`;

const plain = (expression: string) => expression.replace(/\s+/g, '');

/** The arguments of the call whose list starts at `from`, and where its `)` is. */
function argumentsAt(code: string, from: number): [string[], number] {
  const args: string[] = [];
  let depth = 0;
  let start = from;
  for (let i = from; i < code.length; i += 1) {
    const c = code[i] as string;
    if ('([{'.includes(c)) depth += 1;
    else if (')]}'.includes(c) && depth-- === 0) return [[...args, code.slice(start, i)], i];
    else if (c === ',' && depth === 0) {
      args.push(code.slice(start, i));
      start = i + 1;
    }
  }
  return [args, code.length];
}
