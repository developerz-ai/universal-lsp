#!/usr/bin/env bun
/**
 * Gets a published release from every place its users get it from, on the system this runs on:
 *
 *   bun run scripts/release/published.ts <version>
 *
 * It does what the README tells them, word for word: the install script of the latest release,
 * `npx` and `bunx` of `@latest`, the image named `latest`, and `ulsp update` out of an old
 * release, which nothing before the publication can try. Each has to give `<version>`, and what
 * the script installed has to answer a question. install-smoke.ts did the same with the files
 * before they were signed: what fails here and not there is wrong with how they are published.
 */
import { cpSync } from 'node:fs';
import { join } from 'node:path';
import { setTimeout as delay } from 'node:timers/promises';

import { cli } from '../lib/cli.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';
import { scratchDir } from '../lib/scratch.ts';
import {
  expectVersion,
  FIXTURE,
  INSTALL_SCRIPT,
  must,
  PUBLISHED,
  runInstaller,
  SmokeError,
  updateItself,
} from './install-smoke.ts';

const RELEASES = 'https://github.com/developerz-ai/universal-lsp/releases';
const PACKAGE = '@developerz.ai/ulsp@latest';
const IMAGE = 'ghcr.io/developerz-ai/ulsp:latest';

/** npm takes a version at once and serves it minutes later, to each kind of request for itself. */
const PATIENCE = { tries: 40, pauseMs: 30_000 };

/** Runs `attempt` until it holds; after the last try its own error is the answer. */
export async function eventually(
  attempt: () => Promise<void>,
  { tries, pauseMs } = PATIENCE,
): Promise<void> {
  for (let left = tries - 1; ; left--) {
    try {
      return await attempt();
    } catch (error) {
      if (!(error instanceof SmokeError) || left <= 0) throw error;
      await delay(pauseMs);
    }
  }
}

/** The version that `argv` prints, whatever its package manager says around it. */
async function expectPrinted(argv: string[], version: string, env = {}): Promise<void> {
  const said = await must(argv, { ...process.env, ...env });
  if (!said.split(/\r?\n/).includes(version))
    throw new SmokeError(`\`${argv.join(' ')}\` printed ${JSON.stringify(said)}, not ${version}`);
}

/** The install script as it is published, not the one in this tree. */
async function publishedInstaller(dir: string): Promise<string> {
  const url = `${RELEASES}/latest/download/${INSTALL_SCRIPT}`;
  const response = await fetch(url);
  if (!response.ok) throw new SmokeError(`${url} answered ${response.status}`);
  const script = join(dir, INSTALL_SCRIPT);
  await Bun.write(script, response);
  return script;
}

async function check(version: string, dir: string): Promise<void> {
  const script = await publishedInstaller(dir);
  const binary = await runInstaller(script, join(dir, 'new'));
  await expectVersion(binary, version);
  ok(`the install script installs ulsp ${version}`);

  const project = join(dir, 'project');
  cpSync(join(REPO_ROOT, FIXTURE), project, { recursive: true });
  const env = { ...process.env, XDG_CACHE_HOME: join(dir, 'cache') };
  await must([binary, 'init', '--no-marker', project], env);
  const found = await must([binary, 'search', 'parse config', '--root', project], env);
  if (!found.includes('parseConfig')) throw new SmokeError(`ulsp search answered:\n${found}`);
  ok('it indexes a project and answers');

  const windows = process.platform === 'win32';
  const pinned = [windows ? '-Version' : '--version', `v${PUBLISHED}`];
  const old = await runInstaller(script, join(dir, 'old'), pinned);
  await expectVersion(old, PUBLISHED);
  ok(`ulsp update in ${PUBLISHED}: ${await updateItself(old, join(dir, 'state'), version)}`);

  // npx is a .cmd there, which only a shell starts.
  const npx = [...(windows ? ['cmd', '/c'] : []), 'npx', '-y', PACKAGE, '--version'];
  // One cache for all tries, as a user has: npm may list a version whose binary it does not serve
  // yet, and the copy that npx keeps of that has to get well by itself (packages/npm/ulsp/bin/ulsp).
  const npmCache = { npm_config_cache: join(dir, 'npm') };
  await eventually(() => expectPrinted(npx, version, npmCache));
  let tries = 0;
  await eventually(() => {
    const cache = join(dir, `bun-${tries++}`);
    const bunx = [process.execPath, 'x', PACKAGE, '--version'];
    return expectPrinted(bunx, version, { BUN_INSTALL_CACHE_DIR: cache, TMPDIR: dir });
  });
  ok(`npx and bunx run ulsp ${version}`);

  if (process.platform === 'linux') {
    await expectPrinted(['docker', 'run', '--rm', '--pull', 'always', IMAGE, '--version'], version);
    ok(`the image ${IMAGE} is ulsp ${version}`);
  }
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run scripts/release/published.ts <version>',
    about: 'Get the published ulsp <version> from each public place, as its users do.',
    args: [1, 1],
  });
  const version = (args[0] as string).replace(/^v/, '');
  try {
    using scratch = scratchDir('ulsp-published-');
    await check(version, scratch.dir);
  } catch (error) {
    if (!(error instanceof SmokeError)) throw error;
    fail(error.message);
    process.exit(1);
  }
}
