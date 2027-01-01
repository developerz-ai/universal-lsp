#!/usr/bin/env bun
/**
 * bin/release: cut a release as whoever runs it. What it does is in cut.ts; what comes before and
 * after, in docs/engine/releasing.md.
 */
import { cli, type Usage, usageExit, wantsHelp } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { detectRepo, GhError, PrError, realDeps } from '../lib/gh.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { EXIT } from '../lib/pr-checks.ts';
import { type ReleaseDeps, ReleaseError, releasePulls, releaseTags, signedIn } from './cut.ts';

interface Command extends Usage {
  run: typeof releasePulls;
}

export const COMMANDS: Command[] = [
  {
    usage: 'bin/release pr [--dry-run]',
    about:
      'open the release PR of each product that has something to release, or write the open one anew, ' +
      'as the account `gh` is signed in with (or GH_TOKEN); --dry-run prints it and writes nothing',
    switches: ['--dry-run'],
    run: releasePulls,
  },
  {
    usage: 'bin/release tag [--dry-run]',
    about:
      'after the merge: tag it, open the draft and start release.yml and what else runs there; ' +
      'run again after a failure, it goes on from where that ended',
    switches: ['--dry-run'],
    run: releaseTags,
  },
];

const EXIT_CODES = `exit codes:
  0  done, or with --dry-run: it would be
  1  GitHub refused something; what was written stays, and the same command goes on from there
  2  the command line is wrong; nothing was done
  3  refused: the account, the checkout or the release PR is not as it has to be; nothing was written`;

/** Run one command line; the exit code. */
export async function main(argv: string[], given: ReleaseDeps): Promise<number> {
  let deps = given;
  const [name, ...rest] = argv;
  if (name === undefined || wantsHelp(argv)) {
    const usages = COMMANDS.map(({ usage, about }) => `  ${usage}\n      ${about}`);
    deps.out(['usage: bin/release pr | tag\n', ...usages, `\n${EXIT_CODES}`].join('\n'));
    return name === undefined ? EXIT.usage : EXIT.ok;
  }
  const command = COMMANDS.find(({ usage }) => usage.split(' ')[1] === name);
  if (command === undefined) usageExit(`no command '${name}'`, 'bin/release pr | tag [--dry-run]');
  const { switches } = cli(command, rest);
  try {
    const { token, deps: quiet } = await signedIn(deps);
    deps = quiet;
    return await command.run(deps, await detectRepo(deps), token, switches.has('--dry-run'));
  } catch (error) {
    // Whatever it is: Bun prints an error with all it holds, and one of a request holds its headers.
    const known = [GhError, PrError, ReleaseError].some((type) => error instanceof type);
    const { message, stack } = error as Error;
    deps.err(`✖  ${known ? message : (stack ?? message)}`);
    deps.err(`   What was written stays. \`bin/release ${name}\` again goes on from there.`);
    return EXIT.failed;
  }
}

if (import.meta.main) {
  const git = async (args: string[]) => {
    const done = await run(['git', ...args], REPO_ROOT);
    return done.code === 0 ? done.stdout : undefined;
  };
  process.exit(await main(process.argv.slice(2), { ...realDeps, git, fetch }));
}
