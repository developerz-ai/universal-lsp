/**
 * What a repository holds may be a link to anywhere. The index follows none
 * (docs/engine/filesystem-changes.md), so whoever opens one of its paths later may not either:
 * `core::MappedFile::open_beneath`, `workspace::read_text_beneath`, `read_git_rules` and
 * `read_own_config` open a path below a root and refuse a link on the way and at its end.
 *
 * `ulsp affected` read what a changed link led to, and the `.gitignore` above a workspace was followed
 * where git does not (1.6.0).
 *
 * SCANNED: C++ of engine/src/{index,workspace,mcp}, comments stripped. Refused, outside of the files
 * in MAY: a call that opens a whole path and follows it.
 */

import { cppCode } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCAN = 'engine/src/{index,workspace,mcp}/**/*.{cpp,hpp}';
const FOLLOWS =
  /\b(?:MappedFile::open|core::read_file|read_text_if_exists|read_config_if_exists|fopen)\s*\(|\bstd::ifstream\b/g;

/** Who opens what is no path of the repository, or has looked at it first. */
const MAY = new Map([
  ['engine/src/index/history.cpp', "ulsp's own cache"],
  ['engine/src/workspace/dir_reader_win.cpp', 'asks for the attribute of a link first'],
  ['engine/src/workspace/git_index.cpp', "git's own directory"],
  ['engine/src/workspace/gitignore.cpp', "the user's excludes, and git's own directory"],
  ['engine/src/workspace/read_text.hpp', 'the readers themselves'],
  ['engine/src/workspace/worktree.cpp', "git's own directory, which `.git` may name"],
]);

export const name = 'paths-beneath';
export const describe = 'a path of the repository is opened below its root: no link is followed';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (MAY.has(rel)) continue;
    const text = cppCode(tree.text(rel));
    for (const match of text.matchAll(FOLLOWS)) {
      findings.push({
        file: rel,
        line: text.slice(0, match.index).split('\n').length,
        message:
          `\`${match[0]}\` follows a link out of the repository: core::MappedFile::open_beneath, or ` +
          'read_text_beneath, read_git_rules and read_own_config of workspace/read_text.hpp. Not a ' +
          'path of the repository: name the file and why in MAY. Guard: scripts/lint/paths-beneath.ts',
      });
    }
  }
  return findings;
}
