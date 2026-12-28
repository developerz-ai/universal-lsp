/**
 * `std::call_once` runs its function under the C library's pthread_once. An
 * exception must then unwind through that C frame, and musl's has no unwind
 * tables: std::terminate, in the published static binary only — every test build
 * here links glibc and passes. 0.4.1 and before: one undecodable cache entry or
 * one cancelled LSP request ended the daemon for every session.
 *
 * SCANNED: C/C++ sources under engine/, analysis/, graph-lite/, daemon/, cli/,
 * comments stripped.
 *
 * Fix: `core::Once` (engine/include/engine/core/once.hpp), the same contract.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,graph-lite,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';
const BANNED = /\b(call_once|once_flag|pthread_once)\b/;

export const name = 'no-call-once';
export const describe = 'no exception crosses pthread_once: core::Once, never std::call_once';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    const code = stripComments(tree.text(rel));
    code.forEach((line, index) => {
      const match = BANNED.exec(line);
      if (!match) return;
      findings.push({
        file: rel,
        line: index + 1,
        message:
          `\`${match[1]}\`: what its function throws ends the process in the musl release binary. ` +
          'Use core::Once (engine/core/once.hpp). Guard: scripts/lint/no-call-once.ts',
      });
    });
  }
  return findings;
}
