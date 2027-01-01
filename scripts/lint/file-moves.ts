/**
 * Windows refuses to rename a file, or to replace one, while anybody has it open: a reader, a
 * virus scanner, `ulsp doctor`. For a moment, so whoever tries once fails now and then. An
 * automatic update was installed and could not write down that it was, while the cache waited
 * for its readers in a loop of its own.
 *
 * SCANNED: C++ sources under engine/, daemon/ and cli/, comments stripped. graph-lite has its
 * own replacement (persistence_replace.cpp).
 *
 * Fix: `core::move_file` (engine/include/engine/core/move_file.hpp).
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,daemon,cli}/**/*.{cpp,hpp}';
const BARE = /\b(?:fs|filesystem)::rename\(|\bMoveFile(?:Ex)?[AW]\(/;

/** Who renames by itself, and why it need not wait. */
const ALLOWED: Record<string, string> = {
  'engine/src/core/move_file.cpp': 'the one that waits',
  'engine/src/core/private_publish.cpp': 'waits by core::when_free, and keeps what is there',
  'engine/src/core/log.cpp': 'tries again at the next line, and holds the log until it has',
  'engine/src/edit/staged_file_win.hpp':
    'waits by core::when_free, and keeps what is there; after ReplaceFileW took a name away nobody has it',
  'engine/src/index/history.cpp': 'a directory: refused means that another process made it',
  'engine/src/install/plugin_stage.cpp': 'a directory: refused means that it is published',
};

export const name = 'file-moves';
export const describe = 'a file is renamed by core::move_file, which waits for a reader on Windows';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (rel in ALLOWED) continue;
    const code = stripComments(tree.text(rel));
    code.forEach((line, index) => {
      if (!BARE.test(line)) return;
      findings.push({
        file: rel,
        line: index + 1,
        message:
          'a bare rename: Windows refuses it while a reader or a virus scanner has the file open. ' +
          'Use core::move_file (engine/core/move_file.hpp). Guard: scripts/lint/file-moves.ts',
      });
    });
  }
  return findings;
}
