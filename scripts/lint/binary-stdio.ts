/**
 * Every process entrypoint puts its standard streams in binary mode before
 * anything else runs (engine/include/engine/core/stdio.hpp). On Windows a
 * text-mode stdout writes "\n" as "\r\n", which breaks LSP/MCP Content-Length
 * framing and `--version`'s byte-exact output, and a text-mode stdin ends at
 * 0x1A. Linux never shows it, so nothing but this guard would catch a new
 * entrypoint that forgets.
 *
 * SCANNED: cli/ and daemon/ C++ sources defining `main`. Fix: make
 * `ulsp::core::use_binary_stdio();` the first statement of `main`.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';

const SCAN = '{cli,daemon}/**/*.{cc,cpp}';
const MAIN = /\bint\s+main\s*\([^)]*\)\s*\{/;
export const CALL = 'ulsp::core::use_binary_stdio();';

export const name = 'binary-stdio';
export const describe = 'every main() in cli/ and daemon/ first puts stdio in binary mode';

/** The first statement of `main` in `source`, or null when there is no `main`. */
export function firstStatement(source: string): string | null {
  const match = MAIN.exec(source);
  if (!match) return null;
  const body = source.slice(match.index + match[0].length);
  const statement = body
    .split('\n')
    .map((line) => line.trim())
    .find((line) => line && !line.startsWith('//'));
  return statement ?? '';
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    const first = firstStatement(tree.text(rel));
    if (first === null || first === CALL) continue;
    findings.push({
      file: rel,
      line: 1,
      message:
        `main() must start with \`${CALL}\` (got \`${first}\`): Windows text-mode stdio ` +
        'corrupts LSP/MCP framing. Guard: scripts/lint/binary-stdio.ts',
    });
  }
  return findings;
}
