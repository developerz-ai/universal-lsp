/**
 * The product never starts another process (ADR 0003): no language server, no
 * `git`, no shell. codegraph shells out to `git ls-files`; this engine parses
 * `.gitignore` itself, and this guard is what keeps it that way.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/.
 * Comments are stripped first — prose saying "never fork()" is not a spawn.
 *
 * Fix: do the work in-process. The two files that start ulsp itself are pinned by exact
 * path in no-subprocess-allowlist.ts.
 */
import { cppCodeLines } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { ALLOWLIST } from './no-subprocess-allowlist.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';

/** Each entry: the call shape, and the family named in the finding. */
const SPAWNS: Array<[RegExp, string]> = [
  [/\b(v?fork)\s*\(/, 'fork'],
  [/\b(f?exec(?:v|vp|vpe|ve|l|lp|le))\s*\(/, 'exec'],
  [/\b(posix_spawnp?)\b/, 'posix_spawn'],
  [/\b(_?popen)\s*\(/, 'popen'],
  // Not a member call (`obj.system(`, `p->system(`), not `system_category(`.
  [/(?<![.\w>])((?:std::)?system)\s*\(/, 'system'],
  [/\b(CreateProcess\w*)\b/, 'CreateProcess'],
  [/\b(ShellExecute\w*|WinExec)\b/, 'ShellExecute'],
];

/**
 * Drops `//` tails and `/* … *\/` spans, keeping one output line per input line.
 * A comment marker inside a literal is the literal's (scripts/lib/cpp-code.ts).
 */
export function stripComments(text: string): readonly string[] {
  return cppCodeLines(text);
}

export const name = 'no-subprocess';
export const describe = 'engine/, analysis/, daemon/, cli/ never start a process (ADR 0003)';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (ALLOWLIST.includes(rel)) continue;
    const code = stripComments(tree.text(rel));
    code.forEach((line, index) => {
      for (const [re, family] of SPAWNS) {
        const match = re.exec(line);
        if (!match) continue;
        findings.push({
          file: rel,
          line: index + 1,
          message:
            `\`${match[1]}\` starts a process (${family}); the engine never does (ADR 0003). ` +
            'Do the work in-process. Only what starts ulsp itself (ADR 0013, 0016, 0033) may be ' +
            'path-pinned in scripts/lint/no-subprocess-allowlist.ts. Guard: scripts/lint/no-subprocess.ts',
        });
      }
    });
  }
  return findings;
}
