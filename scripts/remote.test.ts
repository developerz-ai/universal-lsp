import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, cpSync, existsSync, mkdirSync, realpathSync, rmSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { sshTo } from './lib/fixture-ssh.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_FORMAT } from './lib/prereqs.ts';
import { scratchDir } from './lib/scratch.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

/**
 * A clone of acme/origin, a fork of acme/upstream, on branch feat/a, and a `gh` that answers for GitHub.
 * Whoever asks it without a name is told about the upstream, as GH_REPO says here.
 */
let base: string;
let root: string;

const git = async (cwd: string, ...args: string[]) => {
  const res = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], cwd);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  return res.stdout.trim();
};

/** The script of a step of remote.yml. */
const stepOf = async (wanted: string) => {
  const { jobs } = Bun.YAML.parse(
    await Bun.file(`${REPO_ROOT}/.github/workflows/remote.yml`).text(),
  ) as { jobs: { run: { steps: { name?: string; run?: string }[] } } };
  const script = jobs.run.steps.find(({ name }) => name === wanted)?.run;
  if (script === undefined) throw new Error(`remote.yml has no step '${wanted}'`);
  return script;
};

/**
 * What GitHub would do: it notes what was pushed, runs the command as remote.yml does, and hands
 * back what that left. `over` false: it never says that the run ended. `lost`: no download works.
 * It lists CI over that commit first, and our run once. `early`: at the first look it is not there yet,
 * and that is when somebody presses Ctrl-C.
 */
const github = async ({ over = true, lost = false, early = false } = {}) => {
  await Bun.write(`${base}/step.sh`, await stepOf('Run the command'));
  const run7 = (status: string, conclusion: string) =>
    `{"status":"${status}","conclusion":"'${conclusion}'","url":"https://run/7"}`;
  const listed = (id: number, file: string, status: string) =>
    `{"id":${id},"path":".github/workflows/${file}","status":"${status}","conclusion":null,"html_url":"https://run/${id}"}`;
  const ci = listed(9, 'ci.yml', 'completed');
  const both = `echo '{"workflow_runs":[${ci},${listed(7, 'remote.yml', 'in_progress')}]}'`;
  const without = `echo '{"workflow_runs":[${ci}]}'`;
  await Bun.write(
    `${base}/bin/gh`,
    `#!/bin/sh
echo "$@" >> ${base}/asked
case "$*" in
  *acme/origin*) ;;
  *) echo "acme/upstream has no such run" >&2; exit 1 ;;
esac
case "$2" in
  repos/*)
    commit=$(echo "$2" | sed 's/.*head_sha=\\([0-9a-f]*\\).*/\\1/')
    if [ ! -e ${base}/pushed ]; then
      git -C ${base}/origin.git for-each-ref --points-at "$commit" --format='%(refname)' refs/heads/remote > ${base}/pushed
      git -C ${base}/origin.git archive "$commit" | tar -x -C ${base}/there
      cp -r ${base}/there/.remote ${base}/remote
      ${early ? `${without}; kill -INT $PPID` : both}
    else
      ${early ? both : without}
    fi ;;
  view)
    if [ "$3" = 7 ] && ${over}; then
      cd ${base}/there
      RUNNER_TEMP=${base} OUT=${base}/remote/out bash -e ${base}/step.sh > /dev/null 2>&1 && end=success || end=failure
      echo '${run7('completed', '$end')}'
    else echo '${run7('queued', '')}'
    fi ;;
  download)
    ${lost ? 'echo "no route to host" >&2; exit 1' : ''}
    for last; do :; done; cp -r ${base}/remote/out/. "$last" ;;
esac
`,
  );
  chmodSync(`${base}/bin/gh`, 0o755);
};
const remote = (...args: string[]) =>
  run([process.execPath, 'run', `${root}/scripts/remote.ts`, ...args], root, {
    ...process.env,
    GIT_AUTHOR_NAME: 't',
    GIT_AUTHOR_EMAIL: 't@t',
    GIT_COMMITTER_NAME: 't',
    GIT_COMMITTER_EMAIL: 't@t',
    PATH: `${base}/bin:${process.env.PATH}`,
    GH_REPO: 'acme/upstream',
    ULSP_REMOTE_POLL_MS: '1',
  });
const branches = () => git(`${base}/origin.git`, 'for-each-ref', '--format=%(refname:short)');
const cancelled = async () =>
  (await Bun.file(`${base}/asked`).text()).split('\n').filter((line) => line.includes('cancel'));
const there = (path: string) => Bun.file(`${base}/there/${path}`).text();

beforeEach(async () => {
  base = realpathSync(scratchDir('ulsp-remote-test-').dir);
  root = `${base}/repo`;
  for (const dir of ['bin', 'there']) mkdirSync(`${base}/${dir}`);
  await git(base, 'init', '-q', '--bare', '-b', 'main', 'origin.git');
  await git(base, 'clone', '-q', 'origin.git', 'repo');
  await sshTo(base, root, 'acme/origin');
  await git(root, 'checkout', '-q', '-B', 'main');
  cpSync(`${REPO_ROOT}/scripts`, `${root}/scripts`, { recursive: true });
  await Bun.write(`${root}/.gitignore`, '/tmp/\n/secret\n');
  for (const name of ['kept', 'changed', 'gone'])
    await Bun.write(`${root}/${name}`, 'as committed');
  await git(root, 'add', '-A');
  await git(root, 'commit', '-qm', 'base');
  await git(root, 'push', '-q', 'origin', 'main');
  await git(root, 'switch', '-q', '-c', 'feat/a');
});
afterEach(() => rmSync(base, { recursive: true, force: true }));

describe('bin/dev remote', () => {
  it('runs over the checkout as it is, touches nothing here and leaves no branch there', async () => {
    await github();
    await Bun.write(`${root}/changed`, 'as edited');
    rmSync(`${root}/gone`);
    await Bun.write(`${root}/new`, 'known to git');
    await git(root, 'add', '--intent-to-add', 'new');
    await Bun.write(`${root}/notes`, 'mine alone');
    await Bun.write(`${root}/secret`, 'ignored');
    const before = [await git(root, 'status', '--porcelain'), await git(root, 'rev-parse', 'HEAD')];
    // A second run from the same branch, on its way: not this one's to push over or to delete.
    await git(root, 'push', '-q', 'origin', 'HEAD:refs/heads/remote/feat/a/0ther');

    const command = 'seq 100; echo \'it"s\' > "$OUT/given"';
    const done = await remote('--preset', 'asan', command);
    expect(done).toMatchObject({ code: 0 });
    expect(await there('changed')).toBe('as edited');
    expect(await there('new')).toBe('known to git');
    for (const path of ['gone', 'notes', 'secret'])
      expect({ path, there: existsSync(`${base}/there/${path}`) }).toEqual({ path, there: false });
    expect(await there('.remote/run.sh')).toBe(`${command}\n`);
    expect(await there('.remote/preset')).toBe('asan\n');
    // A run is public: it says what goes, all of it, and what git does not know is asked for by name.
    expect(done.stdout).toContain(
      '0 commit(s) origin does not have, 3 uncommitted change(s):\n   M changed\n   D gone\n   A new\n▸',
    );
    expect(done.stderr).toContain('1 file(s) git does not know stay here: notes');

    expect(await Bun.file(`${base}/pushed`).text()).toMatch(
      /^refs\/heads\/remote\/feat\/a\/[0-9a-f]{8}\n$/,
    );
    expect(await branches()).toBe('main\nremote/feat/a/0ther');
    expect([
      await git(root, 'status', '--porcelain'),
      await git(root, 'rev-parse', 'HEAD'),
    ]).toEqual(before);
    // The end of the log, where all of it is, and what the command left.
    expect(done.stdout).toContain('\n100\n');
    expect(done.stdout).not.toContain('\n40\n');
    expect(done.stdout).toContain(`${root}/tmp/remote/7/log.txt`);
    expect(await Bun.file(`${root}/tmp/remote/7/given`).text()).toBe('it"s\n');
  });

  it('pushes nothing when something that would go looks like a secret', async () => {
    await github();
    const token = ['ghp', 'a1B2'.repeat(9)].join('_');
    const refused = async (what: string, command = 'true') => {
      const done = await remote(command);
      expect({ what, code: done.code }).toEqual({ what, code: 1 });
      expect(done.stderr).toContain(`looks like a secret: ${what}. Nothing was pushed`);
      expect(done.stdout + done.stderr).not.toContain(token);
    };
    await refused('the command itself', `TOKEN=${token} ./run`);
    await Bun.write(`${root}/changed`, `token = ${token}`);
    await refused('changed');
    await git(root, 'checkout', '-q', 'changed');
    // Taken out again, and in a commit that would go along all the same.
    await Bun.write(`${root}/.env`, 'A=1');
    await git(root, 'add', '.env');
    await git(root, 'commit', '-qm', 'oops');
    await git(root, 'rm', '-q', '.env');
    await git(root, 'commit', '-qm', 'gone');
    await refused('.env');
    expect(await branches()).toBe('main');
    expect(existsSync(`${base}/asked`)).toBe(false);
    // Known to origin, it is public already.
    await git(root, 'push', '-q', 'origin', 'feat/a');
    expect((await remote('true')).code).toBe(0);
  });

  it('reads every commit that goes whole, whatever this clone believes origin has', async () => {
    await github();
    const token = ['ghp', 'a1B2'.repeat(9)].join('_');
    const refused = async (what: string) => {
      const done = await remote('true');
      expect({ what, code: done.code }).toEqual({ what, code: 1 });
      expect(done.stderr).toContain(`looks like a secret: ${what}. Nothing was pushed`);
      expect(done.stdout + done.stderr).not.toContain(token);
      expect(existsSync(`${base}/asked`)).toBe(false);
    };
    // A text that origin has, under a name that says what it is here.
    cpSync(`${root}/kept`, `${root}/.env`);
    await git(root, 'add', '.env');
    await refused('.env');
    await git(root, 'rm', '-q', '-f', '.env');

    await git(root, 'commit', '-q', '--allow-empty', '-m', `try\n\nwith ${token}`);
    await refused(`the message of ${await git(root, 'rev-parse', '--short', 'HEAD')}`);
    await git(root, 'reset', '-q', '--hard', 'HEAD^');

    // Somebody took a branch down for what was in it: the tracking ref here still names it.
    await Bun.write(`${root}/changed`, token);
    await git(root, 'commit', '-qam', 'oops');
    await git(root, 'push', '-q', 'origin', 'feat/a');
    await git(`${base}/origin.git`, 'update-ref', '-d', 'refs/heads/feat/a');
    expect(await git(root, 'rev-parse', 'origin/feat/a')).toBe(
      await git(root, 'rev-parse', 'HEAD'),
    );
    await refused('changed');
  });

  it('asks the place it pushes to what is public, not the one it fetches from', async () => {
    const open = `${base}/public.git`;
    await git(base, 'init', '-q', '--bare', '-b', 'main', open);
    await git(root, 'push', '-q', open, 'main');
    await Bun.write(`${root}/.env`, 'A=1\n');
    await git(root, 'add', '-f', '.env');
    await git(root, 'commit', '-qm', 'secret');
    await git(root, 'push', '-q', 'origin', 'feat/a'); // private, and has it
    await git(root, 'remote', 'set-url', '--push', 'origin', 'git@github.com:acme/public.git');
    const { code, stderr } = await remote('true');
    expect({ code, stderr }).toMatchObject({
      code: 1,
      stderr: expect.stringContaining('looks like a secret: .env. Nothing was pushed.'),
    });
    await git(root, 'remote', 'set-url', '--add', '--push', 'origin', `${base}/origin.git`);
    const two = await remote('true');
    expect(two.code).not.toBe(0);
    expect(two.stderr).toContain('origin is pushed to 2 places');
    expect(await git(open, 'for-each-ref', '--format=%(refname:short)')).toBe('main');
  });

  it('counts only what origin lacks, though its main has gone on since the last fetch', async () => {
    await github();
    await git(base, 'clone', '-q', 'origin.git', 'other');
    await git(`${base}/other`, 'commit', '-q', '--allow-empty', '-m', 'of somebody else');
    await git(`${base}/other`, 'push', '-q', 'origin', 'HEAD:main');
    await git(root, 'commit', '-q', '--allow-empty', '-m', 'mine');
    const refs = await git(root, 'for-each-ref');
    const done = await remote('true');
    expect(done.code).toBe(0);
    expect(done.stdout).toContain('1 commit(s) origin does not have, 0 uncommitted change(s)\n');
    expect(await git(root, 'for-each-ref')).toBe(refs);
  });

  it("finds the checkout on the runner as it was here, with nothing of the script's in it", async () => {
    await Bun.write(`${root}/.remote/run.sh`, 'true');
    await Bun.write(`${root}/changed`, 'as edited');
    await git(root, 'add', '.remote', 'changed');
    await git(root, 'commit', '-qm', 'the snapshot');
    const env = { ...process.env, RUNNER_TEMP: base };
    expect(await run(['bash', '-ec', await stepOf('Undo the snapshot')], root, env)).toMatchObject({
      code: 0,
    });
    expect(await git(root, 'status', '--porcelain')).toBe('M  changed');
    expect(existsSync(`${base}/remote/run.sh`)).toBe(true);
  });

  it('exits as the command did, though its log goes through a pipe, and leaves no branch', async () => {
    await github();
    const done = await remote('echo said; (exit 7); echo never');
    expect(done.code).toBe(7);
    expect(done.stderr).toContain('failure: https://run/7');
    expect(await Bun.file(`${root}/tmp/remote/7/log.txt`).text()).toBe('said\n');
    expect(await branches()).toBe('main');
    expect(await Bun.file(`${base}/asked`).text()).not.toContain('cancel');
  });

  it('is no success when what the command wrote does not come back', async () => {
    await github({ lost: true });
    const done = await remote('true');
    expect(done.code).toBe(1);
    expect(done.stderr).toContain(
      'it passed, but what it wrote did not come back: no route to host',
    );
    expect(done.stderr).toContain(
      `gh run download 7 --repo acme/origin -n out -D ${root}/tmp/remote/7`,
    );
    expect(done.stdout).not.toContain('done;');
  });

  it('says so when origin takes no push, and has nothing to delete', async () => {
    await github();
    await Bun.write(`${base}/origin.git/hooks/pre-receive`, '#!/bin/sh\necho not today; exit 1\n');
    chmodSync(`${base}/origin.git/hooks/pre-receive`, 0o755);
    const done = await remote('true');
    expect(done.code).toBe(1);
    expect(done.stderr).toContain('not today');
    expect(done.stderr).not.toContain('left behind');
    expect(existsSync(`${base}/asked`)).toBe(false);
  });

  it('cancels the run and deletes the branch when it is stopped', async () => {
    await github({ over: false });
    const running = remote('sleep 999');
    // It asks how its run is, so it knows which one that is.
    const asked = async () =>
      existsSync(`${base}/asked`) ? await Bun.file(`${base}/asked`).text() : '';
    while (!(await asked()).includes('run view 7')) await Bun.sleep(5);
    await run(['pkill', '-INT', '-f', `${root}/scripts/remote.ts`]);
    expect((await running).code).not.toBe(0);
    expect(await branches()).toBe('main');
    expect(await cancelled()).toEqual(['run cancel 7 --repo acme/origin']);
  });

  it('cancels its own run alone when it is stopped before it has seen it', async () => {
    await github({ early: true });
    expect((await remote('sleep 999')).code).not.toBe(0);
    expect(await branches()).toBe('main');
    expect(await cancelled()).toEqual(['run cancel 7 --repo acme/origin']);
  });

  it('pushes nothing to a place that is no repository of GitHub: no run would start', async () => {
    await github();
    await git(root, 'remote', 'set-url', 'origin', `https://me:hidden@host/${base}/origin.git`);
    const done = await remote('true');
    expect(done.code).not.toBe(0);
    expect(done.stderr).toContain("origin is pushed to 'https://host/");
    expect(done.stderr).toContain('which is no <owner>/<name> on GitHub');
    expect(done.stdout + done.stderr).not.toContain('hidden');
    expect(existsSync(`${base}/asked`)).toBe(false);
  });

  it('runs a commit of another branch, with nothing of the checkout it was typed in', async () => {
    await github();
    await Bun.write(`${root}/changed`, 'as finished');
    await git(root, 'commit', '-qam', 'done');
    const sha = await git(root, 'rev-parse', 'HEAD');
    await Bun.write(`${root}/changed`, 'the next thing');
    await git(root, 'commit', '-qam', 'half of it');
    await git(root, 'switch', '-q', 'main');
    await Bun.write(`${root}/kept`, 'being written');
    await Bun.write(`${root}/notes`, 'mine alone');

    const done = await remote('--commit', `feat/a@${sha.slice(0, 9)}`, 'true');
    expect(done).toMatchObject({ code: 0, stderr: '' });
    expect(await there('changed')).toBe('as finished');
    expect(await there('kept')).toBe('as committed');
    expect(done.stdout).toContain('1 commit(s) origin does not have, 0 uncommitted change(s)\n');
    expect(await Bun.file(`${base}/pushed`).text()).toStartWith('refs/heads/remote/feat/a/');
    expect(await Bun.file(`${root}/kept`).text()).toBe('being written');

    rmSync(`${base}/asked`);
    const main = await git(root, 'rev-parse', 'main');
    for (const [wrong, why] of [
      [`main@${sha}`, 'is no commit of main'],
      [`feat/a@${main.replace(/./g, '0')}`, 'is no commit of feat/a'],
      [`feat/gone@${sha}`, 'is no commit of feat/gone'],
      [sha, '<branch>@<sha>'],
    ] as const) {
      const refused = await remote('--commit', wrong, 'true');
      expect({ wrong, code: refused.code }).toEqual({ wrong, code: 2 });
      expect(refused.stderr).toContain(why);
    }
    expect(existsSync(`${base}/asked`)).toBe(false);
  });

  it('finds on the runner what `bin/check` cannot do without', async () => {
    expect(await stepOf('Install toolchain')).toContain(` ${PINNED_CLANG_FORMAT}`);
  });

  it('refuses a tree main fills no cache for, and pushes nothing', async () => {
    await github();
    expect((await remote('--preset', 'tsan', 'true')).code).toBe(2);
    expect((await remote(' ')).code).toBe(2);
    expect(existsSync(`${base}/asked`)).toBe(false);
  });
});
