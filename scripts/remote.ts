#!/usr/bin/env bun
/**
 * bin/dev remote: one command on a GitHub runner, over this checkout as it is now.
 *
 * The checkout goes to a branch of its own, with the command in .remote/, which starts
 * .github/workflows/remote.yml (scripts/lib/on-runner.ts: what is pushed, and that ALL OF IT IS PUBLIC
 * FOR GOOD). This prints the end of the log, brings back what the command wrote to $OUT and exits as
 * the command did.
 */
import { existsSync, mkdirSync } from 'node:fs';

import { cli, usageExit } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, warn } from './lib/log.ts';
import { onRunner } from './lib/on-runner.ts';

/** The trees main fills a compiler cache for (`fill` in scripts/lib/ci-plan.ts). */
const PRESETS = ['dev', 'asan', 'release'];
const SHOWN_LINES = 60;

const USAGE = 'bin/dev remote [--preset dev|asan|release] [--commit <branch>@<sha>] <command>';
const { args, values } = cli({
  usage: USAGE,
  about:
    'Runs the command, ONE quoted argument, on a GitHub runner, on your commits and uncommitted changes, with the\n' +
    "tree configured and main's compiler cache there; the next run has the objects of this one.\n" +
    'What it writes to $OUT comes back.\n' +
    '--commit  that commit, and nothing of this checkout: `bin/dev prove` runs a list of them\n' +
    'PUBLIC FOR GOOD: your commits, uncommitted changes, the command and its log. Deleting the branch, which this\n' +
    'does at the end, takes nothing back. It names what goes before it pushes. A file git does not know stays\n' +
    'here until you git add it, an ignored one always, and one that looks like a secret stops it.',
  valued: ['--preset', '--commit'],
  args: [1, 1],
});
const [command = ''] = args;
const preset = values['--preset'] ?? 'dev';
if (!PRESETS.includes(preset)) usageExit(`no preset '${preset}': ${PRESETS.join(', ')}`, USAGE);
if (command.trim() === '') usageExit('the command is empty', USAGE);

/** A commit of a branch, instead of the checkout as it is now on top of HEAD. */
const wanted = values['--commit'];
const [, ofBranch, sha] = /^(.+)@([0-9a-f]{7,40})$/.exec(wanted ?? '') ?? [];
if (wanted !== undefined) {
  if (ofBranch === undefined) usageExit(`--commit '${wanted}' is no <branch>@<sha>`, USAGE);
  const known = ['git', 'merge-base', '--is-ancestor', `${sha}^{commit}`, `refs/heads/${ofBranch}`];
  if ((await run(known, REPO_ROOT)).code !== 0)
    usageExit(`${sha} is no commit of ${ofBranch}, as this clone has them`, USAGE);
}

const { id, repo, url, conclusion } = await onRunner({
  prefix: 'remote',
  workflow: 'remote.yml',
  title: `bin/dev remote: ${command}`,
  brings: 'the command and its log',
  over: `${preset} tree`,
  files: { 'run.sh': command, preset },
  ...(ofBranch !== undefined && sha !== undefined && { commit: { branch: ofBranch, sha } }),
});

const out = `${REPO_ROOT}/tmp/remote/${id}`;
mkdirSync(out, { recursive: true });
const download = ['gh', 'run', 'download', String(id), '--repo', repo, '-n', 'out', '-D', out];
const got = await run(download, REPO_ROOT);
const log = `${out}/log.txt`;
const back = got.code === 0 && existsSync(log);
if (back) {
  const lines = (await Bun.file(log).text()).trimEnd().split('\n');
  console.log(lines.slice(-SHOWN_LINES).join('\n'));
  if (lines.length > SHOWN_LINES) console.log(`   the ${lines.length} lines: ${log}`);
}
if (conclusion === 'success') {
  if (back) {
    ok(`done; what it wrote to $OUT is in ${out}`);
    process.exit(0);
  }
  fail(`it passed, but what it wrote did not come back: ${got.stderr.trim()}`);
  console.error(`   Fix: ${download.join(' ')}`);
  process.exit(1);
}
if (!back)
  warn(
    `nothing came back, so it may not have come to the command: gh run view ${id} --repo ${repo} --log-failed`,
  );
fail(`${conclusion}: ${url}${back ? `\n   its log: ${log}` : ''}`);
// The command's own status, unless it passed and a step after it failed.
const status = Bun.file(`${out}/exit-code`);
process.exit(((await status.exists()) && Number(await status.text())) || 1);
