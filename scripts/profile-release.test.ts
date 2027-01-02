import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
  cpSync,
  lstatSync,
  mkdirSync,
  readlinkSync,
  realpathSync,
  rmSync,
  symlinkSync,
} from 'node:fs';

import { run } from './lib/cmd.ts';
import { sshTo } from './lib/fixture-ssh.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

setDefaultTimeout(60_000);

/** A clone with an origin of its own, on branch feat/a, and a `gh` whose run made some profiles. */
let base: string;
let root: string;

const git = async (cwd: string, ...args: string[]) => {
  const res = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], cwd);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  return res.stdout.trim();
};

/** Runs it, where the runners of `made` came through. `meanwhile`: a line of sh, as they work. */
async function release(made: string[], conclusion = 'success', meanwhile = ':') {
  await Bun.write(
    `${base}/bin/gh`,
    `#!/bin/sh
case "$*" in
  *acme/origin*) ;;
  *) echo "acme/upstream has no such run" >&2; exit 1 ;;
esac
case "$2" in
  repos/*)
    commit=$(echo "$2" | sed 's/.*head_sha=\\([0-9a-f]*\\).*/\\1/')
    ${meanwhile}
    git -C ${base}/origin.git for-each-ref --points-at "$commit" --format='%(refname:short)' >> ${base}/pushed
    git -C ${base}/origin.git show "$commit:kept" > ${base}/kept
    echo '{"workflow_runs":[{"id":7,"path":".github/workflows/profile.yml","status":"completed","conclusion":"${conclusion}","html_url":"https://run/7"}]}' ;;
  download)
    for last; do :; done
    for system in ${made.join(' ')}; do
      mkdir "$last/profile-$system"; echo "new $system" > "$last/profile-$system/$system.tar.zst"
    done ;;
esac
`,
  );
  chmodSync(`${base}/bin/gh`, 0o755);
  return run([process.execPath, 'run', `${root}/scripts/profile-release.ts`], root, {
    ...process.env,
    GIT_AUTHOR_NAME: 't',
    GIT_AUTHOR_EMAIL: 't@t',
    GIT_COMMITTER_NAME: 't',
    GIT_COMMITTER_EMAIL: 't@t',
    PATH: `${base}/bin:${process.env.PATH}`,
    GH_REPO: 'acme/upstream',
    ULSP_REMOTE_POLL_MS: '1',
  });
}
const profile = (system: string) => Bun.file(`${root}/cmake/profiles/${system}.tar.zst`).text();

beforeEach(async () => {
  base = realpathSync(scratchDir('ulsp-profile-release-').dir);
  root = `${base}/repo`;
  mkdirSync(`${base}/bin`);
  await git(base, 'init', '-q', '--bare', '-b', 'main', 'origin.git');
  await git(base, 'clone', '-q', 'origin.git', 'repo');
  await sshTo(base, root, 'acme/origin');
  await git(root, 'checkout', '-q', '-B', 'main');
  cpSync(`${REPO_ROOT}/scripts`, `${root}/scripts`, { recursive: true });
  await Bun.write(
    `${root}/cmake/ReleaseStatic.cmake`,
    'set(ULSP_PROFILED_SYSTEMS linux darwin windows)\n',
  );
  await Bun.write(`${root}/cmake/profiles/darwin.tar.zst`, 'old darwin\n');
  await Bun.write(`${root}/kept`, 'as committed');
  await git(root, 'add', '-A');
  await git(root, 'commit', '-qm', 'base');
  await git(root, 'push', '-q', 'origin', 'main');
  await git(root, 'switch', '-q', '-c', 'feat/a');
});
afterEach(() => rmSync(base, { recursive: true, force: true }));

describe('bin/dev profile-release', () => {
  it('puts the profile of each system into the checkout, and leaves no branch behind', async () => {
    await Bun.write(`${root}/kept`, 'as edited');
    const done = await release(['linux', 'darwin', 'windows']);
    expect(done).toMatchObject({ code: 0 });
    for (const system of ['linux', 'darwin', 'windows'])
      expect(await profile(system)).toBe(`new ${system}\n`);
    expect(await Bun.file(`${base}/pushed`).text()).toMatch(/^profile\/feat\/a\/[0-9a-f]{8}\n$/);
    // Of the checkout as it was, which is said before it goes.
    expect(await Bun.file(`${base}/kept`).text()).toBe('as edited');
    expect(done.stdout).toContain('goes public, for good: the logs, 0 commit(s)');
    expect(await git(`${base}/origin.git`, 'for-each-ref', '--format=%(refname:short)')).toBe(
      'main',
    );
  });

  it('writes over no profile that git does not have: refused before the half hour', async () => {
    await Bun.write(`${root}/cmake/profiles/darwin.tar.zst`, 'mine');
    await Bun.write(`${root}/cmake/profiles/linux.tar.zst`, 'mine too');
    const refused = await release(['linux', 'darwin', 'windows']);
    expect(refused.code).toBe(1);
    expect(refused.stderr).toContain(
      'cmake/profiles/linux.tar.zst cmake/profiles/darwin.tar.zst: changed here and not in git',
    );
    expect(await Bun.file(`${base}/pushed`).exists()).toBe(false);
    expect([await profile('darwin'), await profile('linux')]).toEqual(['mine', 'mine too']);
    // Staged, git has them.
    await git(root, 'add', 'cmake/profiles');
    expect((await release(['linux', 'darwin', 'windows'])).code).toBe(0);
    expect(await profile('darwin')).toBe('new darwin\n');
  });

  it('takes the place of a link, and leaves the file that it leads to', async () => {
    const link = `${root}/cmake/profiles/darwin.tar.zst`;
    await Bun.write(`${root}/draft`, 'mine');
    rmSync(link);
    symlinkSync('../../draft', link);
    // Git has the link then, and knows nothing of the draft.
    await git(root, 'add', 'cmake/profiles');
    expect((await release(['linux', 'darwin', 'windows'])).code).toBe(0);
    expect(await Bun.file(`${root}/draft`).text()).toBe('mine');
    expect(await profile('darwin')).toBe('new darwin\n');
    expect(lstatSync(link).isFile()).toBe(true);
  });

  it('nor over a link that git does not have, though what it names is not there', async () => {
    const link = `${root}/cmake/profiles/darwin.tar.zst`;
    rmSync(link);
    symlinkSync('not-there', link);
    const refused = await release(['linux', 'darwin', 'windows']);
    expect(refused.code).toBe(1);
    expect(refused.stderr).toContain('darwin.tar.zst: changed here and not in git');
    expect(readlinkSync(link)).toBe('not-there');
  });

  it('nor over one that was changed as the runners worked, and brings the others', async () => {
    const edit = `echo mine > ${root}/cmake/profiles/darwin.tar.zst`;
    const done = await release(['linux', 'darwin', 'windows'], 'success', edit);
    expect(done.code).toBe(1);
    expect(done.stderr).toContain('darwin.tar.zst was changed here while the runners worked');
    expect(done.stderr).toContain('gh run download 7 --repo acme/origin -n profile-darwin');
    expect(await profile('darwin')).toBe('mine\n');
    expect(await profile('linux')).toBe('new linux\n');
  });

  it('is red where the run is, though each system made one', async () => {
    const done = await release(['linux', 'darwin', 'windows'], 'failure');
    expect(done.code).toBe(1);
    expect(done.stderr).toContain('the run ended with failure');
  });

  it('is red for a system that made none, which keeps the one it has', async () => {
    const done = await release(['linux', 'windows'], 'failure');
    expect(done.code).toBe(1);
    expect(done.stderr).toContain('no new profile for darwin: https://run/7');
    expect(await profile('darwin')).toBe('old darwin\n');
    expect(await profile('linux')).toBe('new linux\n');
  });
});
