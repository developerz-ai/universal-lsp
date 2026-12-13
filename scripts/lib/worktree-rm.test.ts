import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  realpathSync,
  rmSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { HELD_ENV, lockTree } from './tree-lock.ts';
import { findWorktree, judgeRemoval, keepsakes, ownWorktrees } from './worktree-rm.ts';
import type { MergedPr } from './worktrees.ts';

setDefaultTimeout(60_000);

/** A clone with an origin of its own, and one pushed worktree: `feat/a` in feat-a. */
let base: string;
let root: string;
let tree: string;

const git = async (cwd: string, ...args: string[]) => {
  const res = await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@t', ...args], cwd);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  return res.stdout.trim();
};
const write = (path: string, text = 'x') => {
  mkdirSync(join(path, '..'), { recursive: true });
  writeFileSync(path, text);
};

beforeEach(async () => {
  base = realpathSync(mkdtempSync(join(tmpdir(), 'ulsp-worktree-')));
  root = `${base}/repo`;
  tree = `${root}/.claude/worktrees/feat-a`;
  await git(base, 'init', '-q', '--bare', '-b', 'main', 'origin.git');
  await git(base, 'clone', '-q', 'origin.git', 'repo');
  await git(root, 'checkout', '-q', '-B', 'main');
  for (const path of ['.gitignore', 'CMakePresets.json'])
    cpSync(`${REPO_ROOT}/${path}`, `${root}/${path}`);
  cpSync(`${REPO_ROOT}/scripts`, `${root}/scripts`, { recursive: true });
  await git(root, 'add', '-A');
  await git(root, 'commit', '-qm', 'base');
  await git(root, 'push', '-q', 'origin', 'main');
  await git(root, 'worktree', 'add', '-q', '-b', 'feat/a', tree, 'origin/main');
});
afterEach(() => rmSync(base, { recursive: true, force: true }));

async function judge(prs: MergedPr[] = []) {
  const { main, own } = await ownWorktrees(root);
  const wt = findWorktree(main, own, 'feat-a');
  if (typeof wt === 'string') throw new Error(wt);
  return judgeRemoval(root, wt, prs);
}
const reason = async (prs: MergedPr[] = []) => (await judge(prs)).keep;

describe('reasonToKeep', () => {
  it('lets go of a pushed worktree that holds nothing but build output', async () => {
    write(`${tree}/build/dev/CMakeCache.txt`, '# This is the CMakeCache file.\n');
    write(`${tree}/build/dev.lock`, '');
    write(`${tree}/tmp/locks/dev.lock`, '1 2 x');
    write(`${tree}/tmp/check/2026-12-01T10-11-12-345Z-4711.log`, 'full gate\n');
    write(`${tree}/node_modules/x/index.js`);
    expect(await reason()).toBeNull();
  });

  it('keeps every file only this worktree has', async () => {
    for (const [path, why] of [
      ['new.txt', 'uncommitted or untracked files: new.txt'],
      ['CMakePresets.json', 'uncommitted or untracked files: CMakePresets.json'],
      ['.env', 'ignored files no build made: .env'],
      ['build/notes.md', 'ignored files no build made: build/notes.md'],
      ['.claude/settings.local.json', 'ignored files no build made: .claude/'],
    ] as const) {
      const was = existsSync(`${tree}/${path}`) ? readFileSync(`${tree}/${path}`, 'utf8') : null;
      write(`${tree}/${path}`, 'only here');
      expect({ path, reason: await reason() }).toMatchObject({
        path,
        reason: expect.stringContaining(why),
      });
      if (was === null) rmSync(`${tree}/${path}`);
      else write(`${tree}/${path}`, was);
    }
    expect(await reason()).toBeNull();
  });

  it('goes by what a file holds, not by its name and place', () => {
    const log = '2026-12-01T10-11-12-345Z-4711.log';
    const generated = {
      'build/dev/CMakeCache.txt': '# This is the CMakeCache file.\n',
      'build/dev.lock': '',
      'tmp/locks/dev.lock': '1 2 bin/dev build\n',
      [`tmp/check/${log}`]: 'full gate\n',
      '.cache/clangd/index': 'x',
    };
    for (const [path, text] of Object.entries(generated)) write(`${tree}/${path}`, text);
    const ignored = ['.cache/', 'build/', 'tmp/'];
    expect(keepsakes(tree, ignored)).toEqual([]);
    const mine = [
      ...['.cache/mine', 'build/dev/plan.md', 'build/mine/CMakeCache.txt', 'tmp/plan.md'],
      ...['tmp/check/mine.log', `tmp/check/1${log}`, 'tmp/check/2026-12-02T10-11-12-345Z-1.log'],
      ...['tmp/fuzz/crashes/crash-1', 'tmp/locks/dir.lock/plan.md', 'tmp/locks/notes.lock'],
    ];
    for (const path of mine) write(`${tree}/${path}`, 'only here');
    // A directory nobody knows is named once.
    const named = mine.map((path) =>
      path.replace(/(build\/mine|tmp\/fuzz|tmp\/locks\/dir\.lock)\/.*/, '$1/'),
    );
    expect(keepsakes(tree, ignored).sort()).toEqual(named.sort());
  });

  it('keeps an edit git status was told not to show', async () => {
    await git(tree, 'update-index', '--assume-unchanged', 'CMakePresets.json');
    write(`${tree}/CMakePresets.json`, 'only here');
    expect(await reason()).toContain('git status ignores changes to CMakePresets.json');
    await git(tree, 'update-index', '--no-assume-unchanged', 'CMakePresets.json');
    await git(tree, 'update-index', '--skip-worktree', 'CMakePresets.json');
    expect(await reason()).toContain('git status ignores changes to CMakePresets.json');
  });

  it('keeps commits no remote has, until they are pushed or squash-merged', async () => {
    write(`${tree}/a.txt`);
    await git(tree, 'add', 'a.txt');
    await git(tree, 'commit', '-qm', 'a');
    expect(await reason()).toMatch(/1 commit\(s\) of feat\/a \(\w{7}\) are not on a remote/);

    // The PR landed as one new commit on main and its branch is gone.
    const head = await git(tree, 'rev-parse', 'HEAD');
    const merge = await git(root, 'rev-parse', 'origin/main');
    const pr = { number: 1, headRefName: 'feat/a', headRefOid: head, mergeCommit: { oid: merge } };
    expect(await judge([pr])).toMatchObject({
      keep: null,
      proof: [expect.stringContaining('clean'), expect.stringContaining('as PR #1')],
    });
    expect(await reason([{ ...pr, headRefOid: merge }])).toContain('not on a remote');
    // The commits are the proof, not what the branch was called.
    expect(await reason([{ ...pr, headRefName: 'feat/b' }])).toBeNull();

    // The merge commit has to be on the main this checkout knows.
    expect(await reason([{ ...pr, mergeCommit: { oid: head } }])).toContain('not on a remote');
    // One commit after the merge is work the PR never had.
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'later');
    expect(await reason([pr])).toContain('2 commit(s)');

    await git(tree, 'push', '-q', 'origin', 'feat/a');
    expect(await reason()).toBeNull();
  });

  it('lets go of an older state of a merged PR, fetching its head, but not of one commit more', async () => {
    const commit = (name: string) => git(tree, 'commit', '-q', '--allow-empty', '-m', name);
    await commit('first');
    const first = await git(tree, 'rev-parse', 'HEAD');
    // The PR went on elsewhere: its head is on origin only, under the ref GitHub keeps.
    const other = `${base}/other`;
    await git(base, 'clone', '-q', 'origin.git', 'other');
    await git(other, 'fetch', '-q', root, 'feat/a');
    await git(other, 'checkout', '-q', '--detach', 'FETCH_HEAD');
    await git(other, 'commit', '-q', '--allow-empty', '-m', 'second');
    const last = await git(other, 'rev-parse', 'HEAD');
    await git(other, 'push', '-q', 'origin', 'HEAD:refs/pull/150/head');
    const oid = await git(root, 'rev-parse', 'origin/main');
    const pr = { number: 150, headRefName: 'feat/x', headRefOid: last, mergeCommit: { oid } };
    const refs = await git(root, 'for-each-ref');
    const missing = { ...pr, number: 151 };

    // A head it cannot get is no proof, and the refusal says why.
    expect(await reason([missing])).toMatch(/not all in one merged PR.*Could not fetch.*151/s);
    expect(await judge([pr])).toMatchObject({
      keep: null,
      proof: [expect.any(String), expect.stringContaining('merged into main as PR #150')],
    });
    expect(await git(root, 'for-each-ref')).toBe(refs);

    // The near miss: the same history and one commit nobody else has.
    await commit('only here');
    expect(await reason([pr])).toContain('2 commit(s) of feat/a');
    // A commit beside the PR's, not under it.
    await git(tree, 'reset', '-q', '--hard', first);
    await git(tree, 'commit', '-q', '--amend', '--allow-empty', '-m', 'reworded');
    expect(await reason([pr])).toContain('1 commit(s) of feat/a');
  });

  it('keeps a detached commit, a half-done merge, and a locked worktree', async () => {
    await git(tree, 'checkout', '-q', '--detach');
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'x');
    expect(await reason()).toMatch(
      /1 commit\(s\) of its detached HEAD .* not on a local branch or main/,
    );
    // A tracking ref may outlive its branch: no proof for a commit that goes with the worktree.
    await git(tree, 'push', '-q', 'origin', 'HEAD:refs/heads/gone');
    await git(root, 'fetch', '-q');
    await git(`${base}/origin.git`, 'update-ref', '-d', 'refs/heads/gone');
    expect(await reason()).toContain('Give them a branch first');
    await git(root, 'branch', 'kept', await git(tree, 'rev-parse', 'HEAD'));
    expect(await judge()).toMatchObject({
      proof: [expect.any(String), expect.stringContaining('is on a local branch or main')],
    });
    await git(tree, 'checkout', '-q', 'feat/a');
    const gitDir = await git(tree, 'rev-parse', '--absolute-git-dir');
    write(`${gitDir}/MERGE_HEAD`, await git(tree, 'rev-parse', 'HEAD'));
    expect(await reason()).toContain('half done there (MERGE_HEAD)');
    rmSync(`${gitDir}/MERGE_HEAD`);
    await git(root, 'worktree', 'lock', '--reason', 'agent 7', tree);
    expect(await reason()).toContain('locked (agent 7)');
  });

  it('never reaches a worktree outside .claude/worktrees, or the main checkout', async () => {
    await git(root, 'worktree', 'add', '-q', '-b', 'feat/c', `${base}/beside`, 'origin/main');
    const { main, own } = await ownWorktrees(root);
    expect(own.map(({ path }) => path)).toEqual([tree]);
    for (const name of [root, `${base}/beside`, 'feat/c', 'main', '..', '../..', '.', ''])
      expect({ name, found: typeof findWorktree(main, own, name) }).toEqual({
        name,
        found: 'string',
      });
    // The directory was replaced by a link to somewhere else.
    rmSync(tree, { recursive: true });
    symlinkSync(`${base}/beside`, tree);
    expect(await reason()).toContain('resolves to');
    expect(existsSync(`${base}/beside/.gitignore`)).toBe(true);
  });
});

describe('bin/dev worktree', () => {
  /** `prs`: what `gh pr list` answers. */
  const worktree = (cwd: string, args: string[], prs: MergedPr[] = []) => {
    write(
      `${base}/bin/gh`,
      `#!/bin/sh\necho x >> '${base}/asked'\necho '${JSON.stringify(prs)}'\n`,
    );
    chmodSync(`${base}/bin/gh`, 0o755);
    return run([process.execPath, 'run', `${cwd}/scripts/worktree.ts`, ...args], cwd, {
      ...process.env,
      PATH: `${base}/bin:${process.env.PATH}`,
    });
  };

  it('adds from main, removes when nothing is lost, and keeps the branch', async () => {
    const added = await worktree(root, ['add', 'fix/b']);
    const dir = `${root}/.claude/worktrees/fix-b`;
    expect(added).toMatchObject({ code: 0 });
    expect(await git(dir, 'rev-parse', 'HEAD')).toBe(await git(root, 'rev-parse', 'origin/main'));
    expect((await worktree(root, ['add', 'fix/b'])).stderr).toContain('exists already');
    expect((await worktree(root, ['add', 'bad..name'])).stderr).toContain('not a branch name');
    expect((await worktree(root, ['list'])).stdout).toContain('.claude/worktrees/fix-b  fix/b');

    write(`${dir}/.env`, 'SECRET=1');
    const refused = await worktree(root, ['rm', 'fix/b']);
    expect(refused.code).toBe(1);
    expect(refused.stderr).toContain('.env');
    expect(readFileSync(`${dir}/.env`, 'utf8')).toBe('SECRET=1');

    rmSync(`${dir}/.env`);
    expect((await worktree(dir, ['rm', 'fix-b'])).stderr).toContain('runs from inside it');
    expect(existsSync(dir)).toBe(true);

    write(`${dir}/build/dev/CMakeCache.txt`, '# This is the CMakeCache file.\n');
    const dry = await worktree(root, ['rm', 'fix-b', '--dry-run']);
    expect(dry).toMatchObject({ code: 0 });
    for (const line of [
      `would delete ${dir}`,
      'clean:',
      'is on a remote',
      'build/',
      'branch fix/b stays',
    ])
      expect(dry.stdout).toContain(line);
    expect(existsSync(`${dir}/build/dev/CMakeCache.txt`)).toBe(true);
    expect(existsSync(`${dir}/tmp`)).toBe(false);

    const removed = await worktree(root, ['rm', 'fix-b']);
    expect(removed).toMatchObject({ code: 0 });
    // The same account, before the deletion.
    expect(removed.stdout).toStartWith(
      dry.stdout.split('✔')[0]?.replace('would delete', 'deleting') ?? '?',
    );
    expect(existsSync(dir)).toBe(false);
    await git(root, 'show-ref', '--verify', 'refs/heads/fix/b');
  });

  it('removes a squash-merged worktree by its pull request, and not one commit later', async () => {
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'work');
    const head = await git(tree, 'rev-parse', 'HEAD');
    const oid = await git(root, 'rev-parse', 'origin/main');
    const pr = { number: 150, headRefName: 'feat/a', headRefOid: head, mergeCommit: { oid } };
    expect((await worktree(root, ['rm', 'feat-a'])).code).toBe(1);
    await git(root, 'remote', 'set-url', '--push', 'origin', 'https://github.com/o/r.git');
    await git(root, 'config', 'remote.origin.url', 'https://github.com/o/r.git');
    expect((await worktree(root, ['rm', 'feat-a', '--dry-run'], [])).code).toBe(1);
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'later');
    expect((await worktree(root, ['rm', 'feat-a'], [pr])).code).toBe(1);
    await git(tree, 'reset', '-q', '--hard', head);
    const dry = await worktree(root, ['rm', 'feat-a', '--dry-run'], [pr]);
    expect(dry.stdout).toContain('merged into main as PR #150');
    expect(existsSync(tree)).toBe(true);
    expect(await worktree(root, ['rm', 'feat-a'], [pr])).toMatchObject({ code: 0 });
    expect(existsSync(tree)).toBe(false);
  });

  it('asks for the merged pull requests once, however many worktrees need them', async () => {
    for (const name of ['b', 'c']) {
      const dir = `${root}/.claude/worktrees/feat-${name}`;
      await git(root, 'worktree', 'add', '-q', '-b', `feat/${name}`, dir, 'origin/main');
      await git(dir, 'commit', '-q', '--allow-empty', '-m', name);
    }
    await git(root, 'config', 'remote.origin.url', 'https://github.com/o/r.git');
    const listed = await worktree(root, ['list'], []);
    expect(listed.stdout.match(/not on a remote/g)).toHaveLength(2);
    expect(readFileSync(`${base}/asked`, 'utf8').trim().split('\n')).toHaveLength(1);
  });

  it('refuses while a first build runs there, before there is any tree', async () => {
    const inherited = process.env[HELD_ENV];
    const build = await lockTree('dev', 'bin/dev build', tree);
    try {
      const refused = await worktree(root, ['rm', 'feat-a']);
      expect(refused.code).toBe(1);
      expect(refused.stderr).toContain('build/dev is in use by pid');
      expect(existsSync(tree)).toBe(true);
    } finally {
      build[Symbol.dispose]();
      process.env[HELD_ENV] = inherited ?? '';
    }
  });

  it('saves a file written after the first look', async () => {
    // A git that is slow to move: somebody saves a secret meanwhile.
    const real = Bun.which('git');
    write(
      `${base}/bin/git`,
      `#!/bin/sh\n[ "$1 $2" = "worktree move" ] && echo SECRET=1 > "$3/.env"\nexec ${real} "$@"\n`,
    );
    chmodSync(`${base}/bin/git`, 0o755);
    const result = await worktree(root, ['rm', 'feat-a']);
    expect(result.code).toBe(1);
    const moved = `${root}/.claude/worktrees-quarantine/removing-feat-a`;
    expect(result.stderr).toContain(`Nothing was deleted: it is in ${moved}`);
    expect(readFileSync(`${moved}/.env`, 'utf8')).toBe('SECRET=1\n');
    rmSync(`${base}/bin/git`);
    rmSync(`${moved}/.env`);
    expect(await worktree(root, ['rm', 'removing-feat-a'])).toMatchObject({ code: 0 });
    expect(existsSync(moved)).toBe(false);
  });

  it("checks out the branch origin already has, not a new one from main's tip", async () => {
    write(`${tree}/a.txt`);
    await git(tree, 'add', 'a.txt');
    await git(tree, 'commit', '-qm', 'a');
    await git(tree, 'push', '-q', 'origin', 'HEAD:refs/heads/feat/remote');
    expect(await worktree(root, ['add', 'feat/remote'])).toMatchObject({ code: 0 });
    expect(existsSync(`${root}/.claude/worktrees/feat-remote/a.txt`)).toBe(true);
  });
});
