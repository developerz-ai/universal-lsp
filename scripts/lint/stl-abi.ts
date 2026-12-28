/**
 * Some macros change the layout of the standard library's own types. A program linked from objects
 * that differ in one does not link with Microsoft's linker, and breaks as it runs with any other.
 * `ulsp_stl_abi()` (tests/CMakeLists.txt) defines them, and gives the ABI a name that CMake
 * compares, on every system, in all that a target links. A macro defined anywhere else has no
 * name: the mix would show on Windows alone, as `/failifmismatch`.
 *
 * SCANNED: every tracked CMake file and CMakePresets.json, comments stripped, and `#define` in
 * C/C++ sources, third_party/ aside.
 * Fix: ulsp_stl_abi(<target> <abi>); a new ABI is a new name there.
 */
import { REPO_ROOT, trackedFiles } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const MACRO =
  /(?:\b|[-/]D)(_ITERATOR_DEBUG_LEVEL|_HAS_ITERATOR_DEBUGGING|_SECURE_SCL|_GLIBCXX_DEBUG|_GLIBCXX_USE_CXX11_ABI|_LIBCPP_ABI_\w+)\b/;
const CMAKE = /(?:^|\/)CMakeLists\.txt$|\.cmake$|(?:^|\/)CMakePresets\.json$/;
const SOURCE = /\.(?:c|cc|cpp|h|hpp|inc)$/;
/** The one place: the body of the function. */
const HOME = 'tests/CMakeLists.txt';
const FUNCTION = /^function\(ulsp_stl_abi\b[\s\S]*?^endfunction\(\)/m;

export const name = 'stl-abi';
export const describe = 'what decides the ABI of the standard library is defined in one place';

export async function run(root: string = REPO_ROOT, files?: string[]): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const file of files ?? (await trackedFiles())) {
    const cmake = CMAKE.test(file);
    if (file.startsWith('third_party/') || !(cmake || SOURCE.test(file))) continue;
    let text = tree.text(file);
    const blank = (part: string) => part.replace(/[^\n]/g, '');
    if (cmake) text = text.replace(/#.*/g, '');
    if (file === HOME) text = text.replace(FUNCTION, blank);
    for (const [i, line] of text.split('\n').entries()) {
      const macro = MACRO.exec(line)?.[1];
      if (macro === undefined || !(cmake || /^\s*#\s*define\b/.test(line))) continue;
      findings.push({
        file,
        line: i + 1,
        message:
          `${macro} changes the ABI of the standard library, and nothing compares it with what ` +
          `else the program links. Use ulsp_stl_abi(<target> <abi>) (${HOME}). ` +
          'Guard: scripts/lint/stl-abi.ts',
      });
    }
  }
  return findings;
}
