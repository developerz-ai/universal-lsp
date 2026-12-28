/**
 * The list a coordinator proves: commands of several branches, each on a GitHub runner of its own,
 * from its commit. A workstream goes on writing while its last commit is proven, so its checkout
 * is never what runs.
 */
import { digest } from './ci-digest.ts';
import type { RunResult } from './cmd.ts';
import { runPool } from './pool.ts';

/** Of the 20 jobs the org may run at once: a pull request's CI needs the others. */
const AT_ONCE = 8;
const DIGEST_LINES = 30;

export interface Proof {
  branch: string;
  sha: string;
  preset: string;
  command: string;
  /** The commit has the test and not the fix: the command has to fail. */
  fails: boolean;
}

export class ProveError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'ProveError';
  }
}

const LINE = /^(!\s*)?(\S+)\s+([0-9a-f]{7,40})\s+(?:--preset\s+(\S+)\s+)?(\S.*)$/;

/** One proof a line, `[!] <branch> <sha> [--preset <p>] <command>`; `#` starts a comment. */
export function parseProofs(text: string): Proof[] {
  const proofs = text.split('\n').flatMap((raw, at): Proof[] => {
    const line = raw.trim();
    if (line === '' || line.startsWith('#')) return [];
    const [, fails, branch, sha, preset = 'dev', command] = LINE.exec(line) ?? [];
    if (branch === undefined || sha === undefined || command === undefined)
      throw new ProveError(
        `line ${at + 1}, '${line}', is no '[!] <branch> <sha> [--preset <p>] <command>'`,
      );
    return [{ branch, sha, preset, command, fails: fails !== undefined }];
  });
  if (proofs.length === 0) throw new ProveError('the list has no line to prove');
  return proofs;
}

export interface World {
  /** `bin/dev remote` with these arguments. */
  remote(argv: string[]): Promise<RunResult>;
  /** The text of a log that it brought back. */
  log(path: string): Promise<string>;
  say(line: string): void;
}

/** Runs them side by side, says how each ended as it does, and returns how many did not as they had to. */
export async function prove(proofs: Proof[], { remote, log, say }: World): Promise<number> {
  const right = await runPool(proofs, AT_ONCE, async (proof) => {
    const { branch, sha, preset, command, fails } = proof;
    const done = await remote(['--preset', preset, '--commit', `${branch}@${sha}`, command]);
    const passed = done.code === 0;
    // Its log is there when the command ran and failed. Without one nothing is known of it.
    const path = /^\s+its log: (.+)$/m.exec(done.stderr)?.[1];
    const good = passed ? !fails : fails && path !== undefined;
    let how = '';
    if (!passed && path === undefined) how = ': did not run';
    else if (fails) how = passed ? ': passed, and had to fail' : ': failed, as it had to';
    const url = passed ? '' : ` ${/https:\/\/\S+/.exec(done.stderr)?.[0] ?? ''}`;
    say(`${good ? '✔' : '✖'}  ${branch} ${sha.slice(0, 9)}  ${command}${how}${url}`);
    if (passed) return good;
    const why = path === undefined ? done.stderr.trim().split('\n') : digest(await log(path)).lines;
    for (const line of why.slice(0, DIGEST_LINES)) say(`   ${line}`);
    if (path !== undefined) say(`   ${path}`);
    return good;
  });
  return right.filter((good) => !good).length;
}
