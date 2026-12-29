/** The copies that QA makes of a repository, as git has them. */
import { devNull } from 'node:os';

import { run } from '../../lib/cmd.ts';
import { QaError } from './stats.ts';

/** Git inherited from a hook can refer to the caller's checkout. */
export function scipGitOverrides(env: Record<string, string | undefined>) {
  return {
    ...Object.fromEntries(
      Object.keys(env)
        .filter((key) => key.toUpperCase().startsWith('GIT_'))
        .map((key) => [key, undefined]),
    ),
    GIT_CONFIG_GLOBAL: devNull,
    GIT_CONFIG_NOSYSTEM: '1',
    GIT_CONFIG_COUNT: '1',
    GIT_CONFIG_KEY_0: 'core.excludesFile',
    GIT_CONFIG_VALUE_0: devNull,
  };
}

/**
 * What `git` prints, without the settings of this machine: a filter of git-lfs goes and fetches what
 * no check reads, and `core.autocrlf` changes every file.
 */
export async function plainGit(args: string[], env = process.env): Promise<string> {
  const r = await run(['git', ...args], undefined, { ...env, ...scipGitOverrides(env) });
  if (r.code !== 0) throw new QaError(`\`git ${args.join(' ')}\`: ${r.stderr.trim()}`);
  return r.stdout;
}

/**
 * Makes `root` a checkout that tracks every file in it. A copy without git has only its .gitignore,
 * and a project may track what that names: Zod's packages/zod/package.json, without which nobody
 * finds what `import * as z from "zod/v4"` gives. ulsp and CodeGraph then answered for a project
 * that no user has.
 */
export async function trackAll(root: string, env = process.env): Promise<void> {
  await plainGit(['-C', root, 'init', '-q', '--template='], env);
  await plainGit(['-C', root, 'add', '-A', '-f'], env);
}
