import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, existsSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

// It starts hundreds of processes; the CPU budget is what says when it got slow.
setDefaultTimeout(60_000);

const VERSION = '9.8.7';
const PLATFORMS = ['darwin-arm64', 'darwin-x64', 'linux-arm64', 'linux-x64', 'win32-x64'];
const PACKAGES = ['ulsp', ...PLATFORMS.map((platform) => `ulsp-${platform}`)];
const STEP = 'Publish the platform packages, then the meta package';

const workflow = Bun.YAML.parse(
  readFileSync(join(REPO_ROOT, '.github/workflows/release.yml'), 'utf8'),
) as { jobs: { npm: { steps: { name?: string; run?: string }[] } } };
const step = workflow.jobs.npm.steps.find(({ name }) => name === STEP)?.run ?? '';

/** What the step waits, in units of 15 s, for the servers of npm that it does not ask. */
const ELSEWHERE = 20;

/**
 * The step of release.yml as it stands, against a fake `npm` that takes every version and lists
 * a package `late[name]` waits of 15 s after that; Infinity: never. Its file can be had `behind`
 * waits later. `held` were there before.
 */
async function publish(late: Record<string, number>, held: string[] = [], behind = 0) {
  using scratch = scratchDir('ulsp-npm-publish-');
  const dir = scratch.dir;
  mkdirSync(join(dir, 'bin'));
  mkdirSync(join(dir, 'package'));
  const put = (path: string, text: string) => {
    writeFileSync(join(dir, path), text);
    chmodSync(join(dir, path), 0o755);
  };
  for (const name of PACKAGES) {
    put(
      'package/package.json',
      JSON.stringify({ name: `@developerz.ai/${name}`, version: VERSION }),
    );
    const tgz = `developerz.ai-${name}-${VERSION}.tgz`;
    expect((await run(['tar', '-czf', tgz, 'package'], dir)).code).toBe(0);
    put(`late.${name}`, `${Number.isFinite(late[name] ?? 0) ? (late[name] ?? 0) : 1e6}\n`);
    if (held.includes(name)) put(`taken.${name}`, '-1000000\n');
  }
  put('waits', '0\n');
  // They read with the shell's own `read`: a process for each number took the test seconds.
  put(
    'bin/sleep',
    `#!/bin/sh\nread waits < "${dir}/waits"\necho $((waits + $1 / 15)) > "${dir}/waits"\n`,
  );
  // The last argument is the URL that `npm view <spec> dist.tarball` gave.
  put(
    'bin/curl',
    `#!/bin/sh
cd "${dir}"
for url; do :; done
name="\${url#https://files/}"
read waits < waits; read taken < "taken.$name"; read late < "late.$name"
[ $((waits - taken)) -ge $((late + ${behind})) ] || exit 22
`,
  );
  put(
    'bin/npm',
    `#!/bin/sh
cd "${dir}"
read waits < waits
case "$1" in
  publish)
    name="\${2#./developerz.ai-}"; name="\${name%-${VERSION}.tgz}"
    echo "$waits" > "taken.$name"
    echo "publish $name after $waits" >> log ;;
  view)
    name="\${2#@developerz.ai/}"; name="\${name%@${VERSION}}"
    [ -f "taken.$name" ] || exit 1
    read taken < "taken.$name"; read late < "late.$name"
    [ $((waits - taken)) -ge "$late" ] || exit 0
    [ "$3" = dist.tarball ] && echo "https://files/$name" || echo ${VERSION} ;;
esac
`,
  );
  const done = await run(['bash', '-c', step], dir, { PATH: `${dir}/bin:${process.env.PATH}` });
  const log = join(dir, 'log');
  return {
    code: done.code,
    out: done.stdout + done.stderr,
    published: existsSync(log) ? readFileSync(log, 'utf8').trim().split('\n') : [],
  };
}

const parts = (after: number) =>
  PLATFORMS.map((platform) => `publish ulsp-${platform} after ${after}`);

describe('publishing to npm', () => {
  it('publishes the parts first, and the meta package once npm serves each of them', async () => {
    expect(await publish({})).toMatchObject({
      code: 0,
      published: [...parts(0), `publish ulsp after ${ELSEWHERE}`],
    });
    // As at 1.0.0: taken at once, served one after another.
    expect(await publish({ 'ulsp-linux-x64': 3, 'ulsp-win32-x64': 7 })).toMatchObject({
      code: 0,
      published: [...parts(0), `publish ulsp after ${7 + ELSEWHERE}`],
    });
  });

  // As at 1.5.2: listed, and its file a 404 for minutes after that.
  it('waits for the file of each part, not for its name in the list', async () => {
    expect(await publish({ 'ulsp-linux-x64': 3 }, [], 5)).toMatchObject({
      code: 0,
      published: [...parts(0), `publish ulsp after ${8 + ELSEWHERE}`],
    });
  });

  it('never publishes the meta package without a part, and names the part', async () => {
    const { code, out, published } = await publish({ 'ulsp-win32-x64': Number.POSITIVE_INFINITY });
    expect({ code, published }).toEqual({ code: 1, published: parts(0) });
    expect(out).toContain(
      `does not serve them after 20 minutes: @developerz.ai/ulsp-win32-x64@${VERSION}.`,
    );
  });

  it('goes on from where a run before it stopped', async () => {
    const all = PACKAGES.slice(1);
    expect((await publish({}, all.slice(0, 4))).published).toEqual([
      'publish ulsp-win32-x64 after 0',
      `publish ulsp after ${ELSEWHERE}`,
    ]);
    expect((await publish({}, PACKAGES)).published).toEqual([]);
  });
});
