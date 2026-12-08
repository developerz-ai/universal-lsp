/**
 * The shipped `ulsp` binary stays under the cap ADR 0011 pins (§Consequences:
 * "a release-lane guard caps it (start N MB, ratchet down only)"). The cap is
 * read from the ADR itself — one seam: amending the ADR moves the guard.
 *
 * Two modes. In the repo-guard sweep (`bin/check`) there is no release binary,
 * so it checks only that the ADR still states a cap this guard can read. The
 * release lane runs it on the stripped static binary it is about to package:
 *
 *   bun run scripts/lint/binary-size.ts --binary out/ulsp
 */
import { existsSync, statSync } from 'node:fs';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const ADR = 'docs/architecture/decisions/0011-vendored-dependency-set.md';
const CAP = /release-lane guard caps it \(start (\d+) MB/;
const MB = 1_000_000;

export const name = 'binary-size';
export const describe = 'the release binary stays under the ADR 0011 cap';

/** The cap in bytes, or null when the ADR no longer states one in the pinned words. */
export function capFrom(adr: string): number | null {
  const m = CAP.exec(adr);
  return m ? Number(m[1]) * MB : null;
}

export function checkSize(binary: string, bytes: number, cap: number): Finding[] {
  if (bytes <= cap) return [];
  return [
    {
      file: binary,
      line: 0,
      message:
        `${(bytes / MB).toFixed(1)} MB, cap ${cap / MB} MB (${ADR}). Find what grew ` +
        '(`bloaty` or `nm --size-sort`); raising the cap is an ADR amendment with a reason. ' +
        'Guard: scripts/lint/binary-size.ts',
    },
  ];
}

export async function run(root: string = REPO_ROOT, binary?: string): Promise<Finding[]> {
  const adr = `${root}/${ADR}`;
  const cap = existsSync(adr) ? capFrom(await Bun.file(adr).text()) : null;
  if (cap === null) {
    return [
      {
        file: ADR,
        line: 0,
        message:
          `states no binary-size cap this guard can read (pattern ${CAP}). Keep the ` +
          '§Consequences sentence, or update the pattern in scripts/lint/binary-size.ts with it.',
      },
    ];
  }
  if (binary === undefined) return [];
  if (!existsSync(binary)) {
    return [{ file: binary, line: 0, message: 'no such binary: build the release first' }];
  }
  return checkSize(binary, statSync(binary).size, cap);
}

if (import.meta.main) {
  const at = process.argv.indexOf('--binary');
  const binary = at > 0 ? process.argv[at + 1] : undefined;
  if (!binary) {
    console.error('usage: scripts/lint/binary-size.ts --binary <path>');
    process.exit(2);
  }
  const findings = await run(REPO_ROOT, binary);
  for (const f of findings) console.error(`${f.file}: ${f.message}`);
  if (findings.length === 0) {
    console.log(
      `${binary}: ${(statSync(binary).size / MB).toFixed(1)} MB, within the ADR 0011 cap`,
    );
  }
  process.exit(findings.length === 0 ? 0 : 1);
}
