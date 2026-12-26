import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, cpSync, existsSync, mkdirSync, realpathSync, rmSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

/** A clone with an origin of its own, on branch feat/a, and a `gh` that answers for GitHub. */
let base: string;
let root: string;

const git = async (cwd: string, ...args: string[]) => {
  const res = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], cwd);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  return res.stdout.trim();
};

/** What GitHub would do: it notes what was pushed, runs `conclusion`, and hands the log back. */
const github = async (conclusion: string) => {
  await Bun.write(
    `${base}/bin/gh`,
    `#!/bin/sh
echo "$@" >> ${base}/asked
case "$*" in *--jq*) echo 7; exit ;; esac
case "$2" in
  list)
    if [ ! -e ${base}/pushed ]; then
      git -C ${base}/origin.git for-each-ref --format='%(refname)' refs/heads/remote > ${base}/pushed
      git -C ${base}/origin.git archive "$(cat ${base}/pushed)" | tar -x -C ${base}/there
      echo '[{"databaseId":7,"status":"in_progress","conclusion":"","url":"https://run/7"}]'
    else
      echo '[{"databaseId":7,"status":"completed","conclusion":"${conclusion}","url":"https://run/7"}]'
    fi ;;
  download) for last; do :; done; seq 100 > "$last/log.txt" ;;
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
    ULSP_REMOTE_POLL_MS: '1',
  });
const branches = () => git(`${base}/origin.git`, 'for-each-ref', '--format=%(refname:short)');
const there = (path: string) => Bun.file(`${base}/there/${path}`).text();

beforeEach(async () => {
  base = realpathSync(scratchDir('ulsp-remote-test-').dir);
  root = `${base}/repo`;
  for (const dir of ['bin', 'there']) mkdirSync(`${base}/${dir}`);
  await git(base, 'init', '-q', '--bare', '-b', 'main', 'origin.git');
  await git(base, 'clone', '-q', 'origin.git', 'repo');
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
    await github('success');
    await Bun.write(`${root}/changed`, 'as edited');
    rmSync(`${root}/gone`);
    await Bun.write(`${root}/new`, 'known to git');
    await git(root, 'add', '--intent-to-add', 'new');
    await Bun.write(`${root}/notes`, 'mine alone');
    await Bun.write(`${root}/secret`, 'ignored');
    const before = [await git(root, 'status', '--porcelain'), await git(root, 'rev-parse', 'HEAD')];

    const done = await remote('--preset', 'asan', 'bin/dev asan \'^x\'; echo "$OUT"');
    expect(done).toMatchObject({ code: 0 });
    expect(await there('changed')).toBe('as edited');
    expect(await there('new')).toBe('known to git');
    for (const path of ['gone', 'notes', 'secret'])
      expect({ path, there: existsSync(`${base}/there/${path}`) }).toEqual({ path, there: false });
    // A run is public: what git does not know is asked for by name.
    expect(done.stderr + done.stdout).toContain('1 file(s) git does not know stay here: notes');
    expect(await there('.remote/run.sh')).toBe('bin/dev asan \'^x\'; echo "$OUT"\n');
    expect(await there('.remote/preset')).toBe('asan\n');

    expect(await Bun.file(`${base}/pushed`).text()).toBe('refs/heads/remote/feat/a\n');
    expect(await branches()).toBe('main');
    expect([
      await git(root, 'status', '--porcelain'),
      await git(root, 'rev-parse', 'HEAD'),
    ]).toEqual(before);
    // The end of the log, and where all of it is.
    expect(done.stdout).toContain('\n100\n');
    expect(done.stdout).not.toContain('\n40\n');
    expect(done.stdout).toContain(`${root}/tmp/remote/7/log.txt`);
  });

  it('is red on the runner when the command is, though its log goes through a pipe', async () => {
    const { jobs } = Bun.YAML.parse(
      await Bun.file(`${REPO_ROOT}/.github/workflows/remote.yml`).text(),
    ) as { jobs: { run: { steps: { name?: string; run?: string }[] } } };
    const step = jobs.run.steps.find(({ name }) => name === 'Run the command');
    await Bun.write(`${base}/step.sh`, step?.run ?? '');
    const env = { ...process.env, RUNNER_TEMP: base, OUT: `${base}/out` };
    for (const [command, code] of [
      ['echo said; false; echo never', 1],
      ['echo said', 0],
    ] as const) {
      await Bun.write(`${base}/remote/run.sh`, `${command}\n`);
      // As GitHub starts a step that names no shell.
      const done = await run(['bash', '-e', `${base}/step.sh`], base, env);
      expect({ command, code: done.code }).toEqual({ command, code });
      expect(await Bun.file(`${base}/out/log.txt`).text()).toBe('said\n');
    }
  });

  it('fails as the command did, and leaves no branch then either', async () => {
    await github('failure');
    const done = await remote('false');
    expect(done.code).toBe(1);
    expect(done.stderr).toContain('failure: https://run/7');
    expect(await branches()).toBe('main');
    expect(await Bun.file(`${base}/asked`).text()).not.toContain('cancel');
  });

  it('cancels the run and deletes the branch when it is stopped', async () => {
    await github('success');
    // GitHub never says that it is over.
    const gh = await Bun.file(`${base}/bin/gh`).text();
    await Bun.write(`${base}/bin/gh`, gh.replace('"status":"completed"', '"status":"queued"'));
    const running = remote('sleep 999');
    while (!existsSync(`${base}/pushed`)) await Bun.sleep(5);
    await run(['pkill', '-INT', '-f', `${root}/scripts/remote.ts`]);
    expect((await running).code).not.toBe(0);
    expect(await branches()).toBe('main');
    expect(await Bun.file(`${base}/asked`).text()).toContain('run cancel 7');
  });

  it('refuses a tree main fills no cache for, and pushes nothing', async () => {
    await github('success');
    expect((await remote('--preset', 'tsan', 'true')).code).toBe(2);
    expect((await remote(' ')).code).toBe(2);
    expect(existsSync(`${base}/asked`)).toBe(false);
  });
});
