#!/usr/bin/env bun
/** bin/dev prove: what is proven, and how, is in scripts/lib/prove.ts. */
import { cli, usageExit } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { ok, step } from './lib/log.ts';
import { ProveError, parseProofs, prove } from './lib/prove.ts';

const USAGE = 'bin/dev prove <file>';
/**
 * Each of them asks GitHub how its run is, and the account has 5,000 questions an hour for all that
 * it does: three lists at once, asking every 15 s, left it none.
 */
const env = { ULSP_REMOTE_POLL_MS: '60000', ...process.env };
const { args } = cli({
  usage: USAGE,
  about:
    'Runs a list of commands on GitHub runners, 8 side by side, each from its commit, with nothing of any checkout.\n' +
    'One a line: [!] <branch> <sha> [--preset dev|asan|release] <command>\n' +
    '`!` is for a commit that has the test and not the fix: it has to fail. Says how each ended, and why a red one did.\n' +
    'Public for good, as with bin/dev remote.',
  args: [1, 1],
});
const [file = ''] = args;
const list = Bun.file(file);
if (!(await list.exists())) usageExit(`${file} does not exist`, USAGE);
try {
  const proofs = parseProofs(await list.text());
  step(`${proofs.length} to prove`);
  const wrong = await prove(proofs, {
    remote: (argv) => run(['bun', 'run', 'scripts/remote.ts', ...argv], REPO_ROOT, env),
    log: (path) => Bun.file(path).text(),
    say: (line) => console.log(line),
  });
  if (wrong > 0) process.exit(1);
  ok(`all ${proofs.length} ended as they had to`);
} catch (error) {
  if (!(error instanceof ProveError)) throw error;
  usageExit(error.message, USAGE);
}
