/**
 * An answer writes a path with `/` on every system: the index has it so, a handle and `keep` take
 * it so, and an agent that reads `src\till.ts` in one line and `src/till.ts` in the next takes them
 * for two files. `path::string()` and `core::path_text` write what the system does.
 *
 * SCANNED: engine/src/edit and engine/src/mcp/tools, whose errors and lines end in an answer,
 * comments and strings stripped.
 *
 * Fix: `core::path_beneath(root, path)` for a file of the workspace, else `core::path_to_utf8(path)`
 * (engine/core/path_encoding.hpp). The root itself is written by who answers (code_tools.cpp).
 */

import { cppCode } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCAN = 'engine/src/{edit,mcp/tools}/**/*.{cpp,hpp}';
const NATIVE = /\bpath_text\s*\(|(?:\.|->)(?:u8)?string\s*\(\s*\)/g;

export const name = 'answer-paths';
export const describe = 'a path in an answer has `/` on every system: path_beneath, path_to_utf8';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    const text = cppCode(tree.text(rel), 'blank');
    for (const match of text.matchAll(NATIVE)) {
      findings.push({
        file: rel,
        line: text.slice(0, match.index).split('\n').length,
        message:
          `\`${match[0].trim()}\` writes \`\\\` on Windows: use core::path_beneath or ` +
          'core::path_to_utf8 (engine/core/path_encoding.hpp). Guard: scripts/lint/answer-paths.ts',
      });
    }
  }
  return findings;
}
