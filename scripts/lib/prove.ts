/**
 * The list a coordinator proves: commands of several branches, each on a GitHub runner of its own,
 * from its commit. A workstream goes on writing while its last commit is proven, so its checkout
 * is never what runs.
 */
import { cleanLog, compilerErrors, digest } from './ci-digest.ts';
import type { RunResult } from './cmd.ts';
import { runPool } from './pool.ts';

/** Of the 20 jobs the org may run at once: a pull request's CI needs the others. */
const AT_ONCE = 8;
const DIGEST_LINES = 30;
/** One round names them all: each fix that waits for the next error costs a build. */
const ERROR_LINES = 200;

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

const LINE = /^(?:PROVE\s+)?(!\s*)?(\S+)\s+([0-9a-f]{7,40})\s+(?:--preset\s+(\S+)\s+)?(\S.*)$/;

/**
 * One proof a line, `[!] <branch> <sha> [--preset <p>] <command>`; `#` starts a comment. The word
 * PROVE in front of it is what a workstream's report marks its lines with (large-work.md).
 */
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

/** What a log says of tests, in the words of scripts/ctest.ts and of bun. */
function testsIn(log: string): { ran: number; failed: number; suites: string[] } {
  const count = (pattern: RegExp) =>
    [...log.matchAll(pattern)].reduce((sum, [, n]) => sum + Number(n), 0);
  // What is thrown between two tests bun counts apart, as an error. Here it is one more that failed.
  const bunFailed = [...log.matchAll(/^\s*(\d+) fail(?:\n\s*(\d+) errors?)?$/gm)].reduce(
    (sum, [, failed, errors = 0]) => sum + (Number(failed) || Number(errors)),
    0,
  );
  const named = log.matchAll(/^(?:✔ {2}(\w+): \d+ tests?,|✖ {2}test (\w+)\.)/gm);
  return {
    ran:
      count(/^✔ {2}(\d+) tests? passed/gm) -
      count(/^✔ {2}\d+ tests? passed, (\d+) of them skipped/gm) +
      count(/^✖ {2}\d+ of (\d+) tests? failed/gm) +
      count(/^\s*(\d+) pass$/gm) +
      bunFailed,
    failed: count(/^✖ {2}(\d+) of \d+ tests? failed/gm) + bunFailed,
    suites: [...new Set([...named].map(([, green, red]) => (green ?? red) as string))].sort(),
  };
}

/** A command that is there to run tests: a pass without one, or a build that broke, proves nothing. */
const RUNS_TESTS =
  /\bbin\/dev (?:test|asan|tsan)\b|\bbun test\b|\bscripts\/(?:ctest|script-tests)\.ts\b/;
const SUITES_NAMED = 6;
/** How our scripts say that something failed (log.ts). Bun prints what a test made one say. */
const SAYS_FAILED = /^✖ {2}.+/gm;
const PRINTS_ANY = /\bbun test\b|\bscripts\/script-tests\.ts\b/;

/** How it ended, and whether that is what had to happen. */
function judge({ command, fails }: Proof, passed: boolean, log: string | undefined) {
  if (log === undefined)
    return { good: false, how: passed ? ': its log did not come back' : ': did not run' };
  const { ran, failed, suites } = testsIn(log);
  const tests = RUNS_TESTS.test(command);
  if (tests && ran === 0) return { good: false, how: ': no test ran' };
  const more = suites.length > SUITES_NAMED ? ` and ${suites.length - SUITES_NAMED} more` : '';
  const of = suites.length > 0 ? `, of ${suites.slice(0, SUITES_NAMED).join(' ')}${more}` : '';
  // `|| true`, a loop, a script that went on: the exit is of the last command.
  if (passed && failed > 0)
    return { good: false, how: `: exited 0, and ${failed} of ${ran} tests failed${of}` };
  if (passed && fails) return { good: false, how: `: passed, and had to fail${of}` };
  if (passed && !PRINTS_ANY.test(command) && log.match(SAYS_FAILED) !== null)
    return { good: false, how: `: exited 0, and its log says that something failed${of}` };
  if (passed) return { good: true, how: ran > 0 ? `: ${ran} tests ran${of}` : '' };
  if (fails && tests && failed === 0)
    return { good: false, how: `: failed, and none of its ${ran} tests did${of}` };
  const how = failed > 0 ? `: ${failed} of ${ran} tests failed${of}` : ': failed';
  return { good: fails, how: `${how}${fails ? ', as it had to' : ''}` };
}

/** What to read of one that did not simply pass. */
function why(done: RunResult, log: string | undefined): string[] {
  if (log === undefined) return done.stderr.trim().split('\n').slice(0, DIGEST_LINES);
  const errors = compilerErrors(cleanLog(log)).filter((line) => !line.startsWith('FAILED: '));
  if (errors.length > 0) return errors.slice(0, ERROR_LINES);
  if (done.code === 0 && testsIn(log).failed === 0)
    return (log.match(SAYS_FAILED) ?? []).slice(0, DIGEST_LINES);
  return digest(log).lines.slice(0, DIGEST_LINES);
}

/** Runs them side by side, says how each ended as it does, and returns how many did not as they had to. */
export async function prove(proofs: Proof[], { remote, log, say }: World): Promise<number> {
  const right = await runPool(proofs, AT_ONCE, async (proof) => {
    const { branch, sha, preset, command } = proof;
    const done = await remote(['--preset', preset, '--commit', `${branch}@${sha}`, command]);
    const passed = done.code === 0;
    // Its log is there when the command ran, however that ended. Without one nothing is known of it.
    const out = /what it wrote to \$OUT is in (.+)$/m.exec(done.stdout)?.[1];
    const path =
      out === undefined ? /^\s+its log: (.+)$/m.exec(done.stderr)?.[1] : `${out}/log.txt`;
    const text = path === undefined ? undefined : await log(path);
    const { good, how } = judge(proof, passed, text);
    const url = passed ? '' : ` ${/^✖ {2}\w+: (https:\/\/\S+)$/m.exec(done.stderr)?.[1] ?? ''}`;
    say(`${good ? '✔' : '✖'}  ${branch} ${sha.slice(0, 9)}  ${command}${how}${url}`);
    if (passed && good) return good;
    for (const line of why(done, text)) say(`   ${line}`);
    if (path !== undefined) say(`   ${path}`);
    return good;
  });
  return right.filter((good) => !good).length;
}
