/**
 * A page of a mapping that lies past the end of its file is a SIGBUS. Editors and formatters save in
 * place: they cut the file to nothing and write it again. The daemon of every session of the
 * published 1.4.0 ended so, for a TypeScript file over 64 KiB that somebody saved.
 *
 * So `core::MappedFile::open` and `open_beneath` read, and `map` is for the files of ulsp's own cache,
 * which nobody writes in place (docs/engine/cache.md).
 *
 * SCANNED: C++ of engine/, analysis/, daemon/ and cli/, comments stripped. Refused:
 *   - `MappedFile::map(` outside of engine/src/cache/;
 *   - `mmap(` and `MapViewOfFile(` outside of the two files that may: core/mapped_file.cpp, and
 *     crash/handler_posix.cpp, whose memory is of no file.
 */

import { cppCode } from '../lib/cpp-code.ts';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{cpp,hpp}';
const ASKED = /\bMappedFile::map\s*\(/g;
const BY_HAND = /\b(?:mmap|MapViewOfFile)\s*\(/g;
const MAY = ['engine/src/core/mapped_file.cpp', 'engine/src/crash/handler_posix.cpp'];

export const name = 'mapped-files';
export const describe =
  'only files of the cache are mapped: a save in place ends who maps a source';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (MAY.includes(rel)) continue;
    const text = cppCode(tree.text(rel));
    const asked = rel.startsWith('engine/src/cache/') ? [] : [...text.matchAll(ASKED)];
    for (const match of [...asked, ...text.matchAll(BY_HAND)]) {
      findings.push({
        file: rel,
        line: text.slice(0, match.index).split('\n').length,
        message:
          `\`${match[0]}\` ends the process when somebody saves that file in place: read it with ` +
          'core::MappedFile::open or open_beneath. Guard: scripts/lint/mapped-files.ts',
      });
    }
  }
  return findings;
}
