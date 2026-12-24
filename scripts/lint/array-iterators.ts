/**
 * What an algorithm finds in a `std::array` is a pointer in libstdc++ and libc++
 * and a class in Microsoft's library: `const auto* at = std::ranges::find(kTable, x)`
 * compiles everywhere but on Windows. clang-tidy asks for exactly that `auto*` on
 * Linux (readability-qualified-auto), so it is written again and again.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, graph-lite/, daemon/, cli/ and
 * tests/, comments stripped: a pointer bound to a find, a bound, an extreme or a
 * begin() of an array the same file declares as `std::array`.
 *
 * Fix: a plain array (`constexpr T kTable[]{...}`, compared with `std::end(kTable)`),
 * whose iterators are pointers everywhere.
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,graph-lite,daemon,cli,tests}/**/*.{cpp,h,hpp}';
const ALGORITHM =
  'find\\w*|\\w+_bound|partition_point|max_element|min_element|adjacent_find|c?begin|c?end';
const BOUND = new RegExp(
  `\\*\\s*(?:const\\s+)?\\w+\\s*=\\s*(?:std::(?:ranges::)?(?:${ALGORITHM})\\s*\\(\\s*(\\w+)|(\\w+)\\.c?(?:begin|end)\\()`,
  'g',
);

export const name = 'array-iterators';
export const describe = 'no pointer is bound to an iterator of a std::array: on Windows it is none';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const code = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    if (!code.includes('std::array')) continue;
    for (const match of code.matchAll(BOUND)) {
      const array = match[1] ?? match[2];
      if (!new RegExp(`\\bstd::array\\b[^;(){}=]*\\b${array}\\s*[{=;]`).test(code)) continue;
      findings.push({
        file: rel,
        line: code.slice(0, match.index).split('\n').length,
        message:
          `a pointer to an element of the std::array \`${array}\`: its iterator is a class on Windows. ` +
          `Declare a plain array and compare with std::end(${array}). Guard: scripts/lint/array-iterators.ts`,
      });
    }
  }
  return findings;
}
