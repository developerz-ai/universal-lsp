/**
 * <windows.h> defines `near` and `far` as macros that expand to nothing: 16-bit
 * pointers, kept for source that is older than this language. `void near(...)`
 * in a header is then a function without a name, in each file that includes the
 * Windows headers before it, and the error is about something else.
 *
 * WHY THIS IS MECHANICAL: nobody who builds on Linux or macOS sees it. The one
 * job that does runs last, and a method had to be renamed in eight files.
 *
 * SCANNED: headers under graph-lite/, engine/, analysis/, daemon/ and cli/, and the
 * sources of one platform (`*_win.cpp`, `*_windows.cpp`), comments and strings
 * stripped. A local of any other source is out of reach of the macro.
 *
 * Fix: another name.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const ROOTS = '{graph-lite,engine,analysis,daemon,cli}';
const SCAN = [`${ROOTS}/**/*.{h,hpp}`, `${ROOTS}/**/*_{win,windows}.cpp`];
const MACROS = /\b(near|far)\b/;

export const name = 'windows-macros';
export const describe = 'no header names something `near` or `far`: <windows.h> defines both away';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const pattern of SCAN) {
    for (const rel of tree.files(pattern)) {
      const code = stripComments(tree.text(rel));
      code.forEach((line, index) => {
        const match = MACROS.exec(line.replace(/"(?:[^"\\]|\\.)*"/g, '""'));
        if (!match) return;
        findings.push({
          file: rel,
          line: index + 1,
          message:
            `\`${match[1]}\` is a macro of <windows.h> that expands to nothing: give it another name. ` +
            'Guard: scripts/lint/windows-macros.ts',
        });
      });
    }
  }
  return findings;
}
