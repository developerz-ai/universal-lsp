#!/usr/bin/env bun
/**
 * bin/pr: work a pull request's review round. List the open threads, answer them from
 * one checked replies file, wait for CI and the review, read why CI failed, merge.
 * Everything goes through the `gh` CLI (scripts/lib/gh.ts); no token passes through here.
 */
import { readFileSync, writeFileSync } from 'node:fs';
import { resolve } from 'node:path';

import { cli, type Parsed, type Usage, usageExit, wantsHelp } from './lib/cli.ts';
import { type Deps, detectRepo, GhError, PrError, type Repo, realDeps } from './lib/gh.ts';
import { EXIT, merge, parseDuration, wait } from './lib/pr-checks.ts';
import { ciReport } from './lib/pr-ci.ts';
import {
  allThreads,
  formatThreads,
  openThreads,
  parseReplies,
  planReplies,
  postReplies,
  template,
  where,
} from './lib/pr-threads.ts';
import { lockTree } from './lib/tree-lock.ts';

export const EXIT_CODES = `exit codes:
  0  done: listed, replied, merged; wait and ci: nothing failed and no thread is open;
     ci --full: the log was retrieved (it says nothing about CI or threads)
  1  a gh call failed (its command and stderr are printed), or a reply failed
  2  the command line is wrong; nothing was done
  3  refused or not ready: the replies file does not check out, the PR is not CLEAN,
     a thread is open, a check failed, the review was skipped, it conflicts with its base,
     or it is a release whose code the deep checks have not passed; nothing was posted or merged
  4  the head moved while waiting: someone pushed
  5  timed out waiting`;

interface Command extends Usage {
  run(parsed: Parsed, deps: Deps, repo: Repo, pr: number): Promise<number>;
}

const SHA = /^[0-9a-f]{40}$/;
const sha = (parsed: Parsed, usage: string) => {
  const given = parsed.values['--sha'];
  if (given !== undefined && !SHA.test(given))
    usageExit(`--sha '${given}' is not a full sha`, usage);
  return given;
};
const timeout = (parsed: Parsed, usage: string) => {
  const given = parsed.values['--timeout'] ?? '4h';
  const ms = parseDuration(given);
  if (ms === undefined) usageExit(`--timeout '${given}' is not like 90s, 30m or 4h`, usage);
  return ms;
};

/** In the order `bin/pr --help` prints them. The first word after bin/pr is the name. */
export const COMMANDS: Command[] = [
  {
    usage: 'bin/pr threads <N> [--json] [--template <file>]',
    about:
      'every open review thread of PR N, the count first; --template writes a replies file to fill in',
    switches: ['--json'],
    valued: ['--template', '--repo'],
    args: [1, 1],
    async run({ switches, values }, deps, repo, pr) {
      const open = await openThreads(deps, repo, pr);
      const file = values['--template'];
      if (file !== undefined) {
        try {
          // 'wx': a file that appears after a check would still be truncated; this cannot.
          writeFileSync(file, template(pr, open), { flag: 'wx' });
        } catch (error) {
          if ((error as NodeJS.ErrnoException).code !== 'EEXIST') throw error;
          throw new PrError(`${file} exists; delete it or name another file`);
        }
        deps.err(`wrote ${open.length} thread(s) to ${resolve(file)}`);
      }
      if (switches.has('--json')) deps.out(JSON.stringify(open, null, 2));
      else for (const line of formatThreads(open)) deps.out(line);
      return EXIT.ok;
    },
  },
  {
    usage: 'bin/pr reply <N> <file> [--dry-run] [--partial]',
    about:
      'answer and resolve each thread the file names (id<TAB>reply), after checking every line; ' +
      'resolved threads are skipped',
    switches: ['--dry-run', '--partial'],
    valued: ['--repo'],
    args: [2, 2],
    async run({ args: [, file], switches }, deps, repo, pr) {
      if (deps.platform === 'win32') {
        deps.err(
          '✖  bin/pr reply takes no lock across processes on Windows (tree-lock.ts), so two ' +
            'runs could post the same reply. Run it from Linux, macOS or WSL. Nothing was posted.',
        );
        return EXIT.refused;
      }
      const parsed = parseReplies(readFileSync(file as string, 'utf8'));
      // One reply run per PR, from its read of the threads to its last resolve: a second
      // waits here, then plans from what the first left. The kernel drops the lock with
      // its holder, so a killed run leaves nothing to clean up.
      using _held = await lockTree(
        `pr-reply-${pr}`,
        `bin/pr reply ${pr}`,
        deps.lockRoot,
        (who) => `PR ${pr}'s replies are being posted by ${who}`,
      );
      const threads = await allThreads(deps, repo, pr);
      const plan = planReplies(pr, parsed.replies, threads, switches.has('--partial'));
      const errors = [...parsed.errors, ...plan.errors];
      if (errors.length > 0) {
        for (const error of errors) deps.err(`✖  ${error}`);
        deps.err(`✖  ${file}: ${errors.length} problem(s). Nothing was posted.`);
        return EXIT.refused;
      }
      if (switches.has('--dry-run')) {
        for (const { thread, reply } of plan.post)
          deps.out(`would reply to ${thread.id} ${where(thread)}: ${reply.text.split('\n')[0]}`);
        for (const { thread } of plan.skip) deps.out(`would skip ${thread.id}: already resolved`);
        deps.out(`dry run: ${plan.post.length} to post, ${plan.skip.length} to skip; nothing sent`);
        return EXIT.ok;
      }
      const result = await postReplies(deps, plan);
      deps.out(
        `${result.posted} posted+resolved, ${result.skipped} skipped, ${result.failed.length} failed`,
      );
      for (const { id } of result.failed) deps.out(`   failed: ${id}`);
      return result.failed.length === 0 ? EXIT.ok : EXIT.failed;
    },
  },
  {
    usage: 'bin/pr wait <N> [--sha <full sha>] [--timeout 4h]',
    about:
      'every 60 s until each check on the head ended and the review spoke, or it conflicts with its ' +
      "base; then what is not green (with the ci digest), the open threads, the review's text and " +
      'the merge state',
    valued: ['--sha', '--timeout', '--repo'],
    args: [1, 1],
    run(parsed, deps, repo, pr) {
      const options = { timeoutMs: timeout(parsed, this.usage) };
      const head = sha(parsed, this.usage);
      return wait(deps, repo, pr, head === undefined ? options : { ...options, sha: head });
    },
  },
  {
    usage: 'bin/pr ci <N> [--sha <full sha>] [--rerun-failed] [--full <job name>]',
    about:
      'each failed CI job on the head: its link and a digest of why (tests, gate, compiler, ' +
      'perf tables; a re-pin block is saved); --full prints one whole job log',
    switches: ['--rerun-failed'],
    valued: ['--sha', '--full', '--repo'],
    args: [1, 1],
    async run(parsed, deps, repo, pr) {
      const head = sha(parsed, this.usage);
      const full = parsed.values['--full'];
      const options = {
        rerun: parsed.switches.has('--rerun-failed'),
        ...(head === undefined ? {} : { sha: head }),
        ...(full === undefined ? {} : { full }),
      };
      return (await ciReport(deps, repo, pr, options)) === 0 ? EXIT.ok : EXIT.refused;
    },
  },
  {
    usage: 'bin/pr merge <N> [--wait] [--timeout 4h]',
    about:
      'squash-merge at the head, only when CLEAN with no open thread, and a release of ulsp only when ' +
      'the deep checks passed on its code; --wait polls until then and stops at a failed check or a new thread',
    switches: ['--wait'],
    valued: ['--timeout', '--repo'],
    args: [1, 1],
    run(parsed, deps, repo, pr) {
      const options = {
        wait: parsed.switches.has('--wait'),
        timeoutMs: timeout(parsed, this.usage),
      };
      return merge(deps, repo, pr, options);
    },
  },
];

export const commandName = ({ usage }: Usage) => usage.split(' ')[1] ?? '';

const help = () =>
  [
    'usage: bin/pr <command> <N> ... [--repo owner/name]\n',
    ...COMMANDS.map(({ usage, about }) => `  ${usage}\n      ${about}`),
    "\nThe repository is this checkout's (gh repo view) unless --repo names one.",
    'A replies file: one line per thread, its id, a TAB, the reply; \\n is a newline;',
    '# lines and blank lines are ignored. Round: threads --template f → edit f → reply N f.\n',
    EXIT_CODES,
  ].join('\n');

/** Run one command line; the exit code. */
export async function main(argv: string[], deps: Deps): Promise<number> {
  const [name, ...rest] = argv;
  if (name === undefined || wantsHelp([name])) {
    deps.out(help());
    return name === undefined ? EXIT.usage : EXIT.ok;
  }
  const command = COMMANDS.find((c) => commandName(c) === name);
  if (command === undefined)
    usageExit(`no command '${name}'`, `bin/pr ${COMMANDS.map(commandName).join(' | ')}`);
  if (wantsHelp(rest)) {
    deps.out(`usage: ${command.usage} [--repo owner/name]\n\n${command.about}\n\n${EXIT_CODES}`);
    return EXIT.ok;
  }
  const parsed = cli(command, rest);
  const number = parsed.args[0] as string;
  if (!/^[1-9]\d*$/.test(number))
    usageExit(`'${number}' is not a pull request number`, command.usage);
  const given = parsed.values['--repo'];
  if (given !== undefined && !/^[\w.-]+\/[\w.-]+$/.test(given))
    usageExit(`--repo '${given}' is not owner/name`, command.usage);
  try {
    return await command.run(parsed, deps, await detectRepo(deps, given), Number(number));
  } catch (error) {
    if (!(error instanceof GhError || error instanceof PrError)) throw error;
    deps.err(`✖  ${error.message}`);
    return EXIT.failed;
  }
}

if (import.meta.main) {
  process.exit(await main(process.argv.slice(2), realDeps));
}
