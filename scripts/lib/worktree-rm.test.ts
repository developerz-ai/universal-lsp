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

import { LOG_HEAD } from './check-log.ts';
import { run } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { HELD_ENV, lockTree } from './tree-lock.ts';
import {
  findWorktree,
  type Judgement,
  judgeRemovals,
  ownWorktrees,
  sortIgnored,
} from './worktree-rm.ts';

setDefaultTimeout(60_000);

/** What tells a build tree: the cache CMake wrote for it. */
const CACHE = '# This is the CMakeCache file.\n# For build in directory: /moved/build/dev\n';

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

async function judge() {
  const { main, own } = await ownWorktrees(root);
  const wt = findWorktree(main, own, 'feat-a');
  if (typeof wt === 'string') throw new Error(wt);
  return (await judgeRemovals(root, [wt]))[0] as Judgement;
}
const reason = async () => (await judge()).keep;

describe('reasonToKeep', () => {
  it('lets go of a pushed worktree that holds nothing but build output', async () => {
    write(`${tree}/build/dev/CMakeCache.txt`, CACHE);
    write(`${tree}/build/dev.lock`, '');
    write(`${tree}/tmp/locks/dev.lock`, '1 2 x');
    write(`${tree}/tmp/check/2026-12-01T10-11-12-345Z-4711.log`, LOG_HEAD);
    write(`${tree}/node_modules/x/index.js`);
    expect(await reason()).toBeNull();
  });

  it('keeps every file only this worktree has', async () => {
    for (const [path, why] of [
      ['new.txt', 'uncommitted or untracked files: new.txt'],
      ['CMakePresets.json', 'uncommitted or untracked files: CMakePresets.json'],
      ['.env', 'ignored files outside any build tree: .env'],
      ['build/notes.md', 'ignored files outside any build tree: build/notes.md'],
      ['.claude/settings.local.json', 'ignored files outside any build tree: .claude/'],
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
      'build/dev/CMakeCache.txt': CACHE,
      'build/.removing-dev-999999999/CMakeCache.txt': CACHE,
      'build/dev.lock': '',
      'tmp/locks/dev.lock': '1 2 bin/dev build\n',
      [`tmp/check/${log}`]: LOG_HEAD,
      '.cache/clangd/index': 'x',
    };
    for (const [path, text] of Object.entries(generated)) write(`${tree}/${path}`, text);
    const ignored = ['.cache/', 'build/', 'tmp/'];
    const whole = ['.cache/clangd/', 'build/.removing-dev-999999999/', 'build/dev/'];
    expect(sortIgnored(tree, ignored)).toEqual({ mine: [], whole });
    const mine = [
      ...['.cache/mine', 'build/mine/CMakeCache.txt', 'tmp/plan.md'],
      ...['tmp/check/mine.log', `tmp/check/1${log}`, 'tmp/check/2026-12-02T10-11-12-345Z-1.log'],
      ...['tmp/fuzz/crashes/crash-1', 'tmp/locks/dir.lock/plan.md', 'tmp/locks/notes.lock'],
    ];
    for (const path of mine) write(`${tree}/${path}`, 'only here');
    // A directory nobody knows is named once.
    const named = mine.map((path) =>
      path.replace(/(build\/mine|tmp\/fuzz|tmp\/locks\/dir\.lock)\/.*/, '$1/'),
    );
    write(`${tree}/build/dev/plan.md`, 'goes with the tree');
    const sorted = sortIgnored(tree, ignored);
    expect({ mine: sorted.mine.sort(), whole: sorted.whole }).toEqual({
      mine: named.sort(),
      whole,
    });
  });

  it('keeps an edit git status was told not to show', async () => {
    await git(tree, 'update-index', '--assume-unchanged', 'CMakePresets.json');
    write(`${tree}/CMakePresets.json`, 'only here');
    expect(await reason()).toContain('git status ignores changes to CMakePresets.json');
    await git(tree, 'update-index', '--no-assume-unchanged', 'CMakePresets.json');
    await git(tree, 'update-index', '--skip-worktree', 'CMakePresets.json');
    expect(await reason()).toContain('git status ignores changes to CMakePresets.json');
    // A link that leads nowhere is a change too.
    rmSync(`${tree}/CMakePresets.json`);
    expect(await reason()).toBeNull();
    symlinkSync('nowhere', `${tree}/CMakePresets.json`);
    expect(await reason()).toContain('git status ignores changes to CMakePresets.json');
  });

  it('lets a branch go with commits no remote has: the branch stays', async () => {
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'only local');
    expect(await reason()).toBeNull();
    // Amended away, but the history of the branch still has it.
    await git(tree, 'commit', '-q', '--amend', '--allow-empty', '-m', 'reworded');
    expect(await reason()).toBeNull();
  });

  it('keeps commits only the history of this worktree records, and names them', async () => {
    await git(tree, 'checkout', '-q', '--detach');
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'on no branch');
    const lost = await git(tree, 'rev-parse', 'HEAD');
    const why = new RegExp(`1 commit.* on no branch or tag: ${lost.slice(0, 7)}\\w* on no branch`);
    expect(await reason()).toMatch(why);
    // Back on the branch, only HEAD's reflog leads to it, and that goes with the worktree.
    await git(tree, 'checkout', '-q', 'feat/a');
    expect(await reason()).toMatch(why);
    // A ref of a remote may be pruned any day: it keeps nothing.
    await git(tree, 'push', '-q', 'origin', `${lost}:refs/heads/elsewhere`);
    await git(root, 'fetch', '-q');
    expect(await reason()).toMatch(why);
    await git(root, 'update-ref', 'refs/tags/kept', lost);
    expect(await reason()).toBeNull();
  });

  it('keeps commits only a ref of this worktree records', async () => {
    const commit = async (message: string) =>
      git(tree, 'commit-tree', '-m', message, 'HEAD^{tree}', '-p', 'HEAD');
    await git(tree, 'update-ref', 'refs/worktree/mine', await commit('mine'));
    expect(await reason()).toMatch(/1 commit.* on no branch or tag: \w+ mine/);
    await git(tree, 'update-ref', '-d', 'refs/worktree/mine');
    await git(tree, 'update-ref', 'refs/bisect/bad', await commit('bisected'));
    expect(await reason()).toMatch(/1 commit.* on no branch or tag: \w+ bisected/);
    await git(tree, 'update-ref', '-d', 'refs/bisect/bad');
    // Through an annotated tag.
    await git(tree, 'tag', '-a', '-m', 'x', 'tagged', await commit('under a tag'));
    await git(tree, 'update-ref', 'refs/worktree/tagged', 'refs/tags/tagged');
    expect(await reason()).toBeNull();
    await git(tree, 'tag', '-d', 'tagged');
    expect(await reason()).toMatch(/1 commit.* on no branch or tag: \w+ under a tag/);
  });

  it('takes a branch without a commit as one, and still sees what was made before it', async () => {
    const wipe = async () => {
      await git(tree, 'checkout', '-q', '--orphan', 'empty');
      await git(tree, 'rm', '-rqf', '.');
    };
    await wipe();
    expect(await reason()).toBeNull();
    await git(tree, 'checkout', '-q', '-f', '--detach', 'main');
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'on no branch');
    await wipe();
    expect(await reason()).toMatch(/1 commit.* on no branch or tag: \w+ on no branch/);
  });

  it('keeps a worktree somebody works in', async () => {
    if (process.platform !== 'linux') return;
    mkdirSync(`${tree}/docs`, { recursive: true });
    const shell = Bun.spawn(['sleep', '60'], { cwd: `${tree}/docs` });
    try {
      expect(await reason()).toContain(`a process works inside it (pid ${shell.pid})`);
    } finally {
      shell.kill();
      await shell.exited;
    }
    expect(await reason()).toBeNull();
  });

  it('keeps a half-done merge, and a locked worktree', async () => {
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
  /** Programs in `<base>/bin` come before the real ones. */
  const worktree = (cwd: string, args: string[]) =>
    run([process.execPath, 'run', `${cwd}/scripts/worktree.ts`, ...args], cwd, {
      ...process.env,
      PATH: `${base}/bin:${process.env.PATH}`,
    });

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

    write(`${dir}/build/dev/CMakeCache.txt`, CACHE);
    for (const path of ['node_modules/x.js', '.cache/clangd/x', 'build/dev/plan.md'])
      write(`${dir}/${path}`);
    const dry = await worktree(root, ['rm', 'fix-b', '--dry-run']);
    expect(dry).toMatchObject({ code: 0 });
    for (const line of [
      `would delete ${dir}`,
      'no modified or untracked file',
      'is on a branch or a tag',
      'deleted with everything in them, unread: .cache/clangd/ build/dev/ node_modules/',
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

  it('keeps a directory that came after the preview, which did not name it', async () => {
    write(
      `${base}/bin/git`,
      `#!/bin/sh\n[ "$1 $2" = "worktree move" ] && mkdir -p "$3/node_modules" && : > "$3/node_modules/x"\nexec ${Bun.which('git')} "$@"\n`,
    );
    chmodSync(`${base}/bin/git`, 0o755);
    const result = await worktree(root, ['rm', 'feat-a']);
    expect(result.code).toBe(1);
    expect(result.stderr).toContain('node_modules/ was not there');
    expect(existsSync(`${root}/.claude/worktrees-quarantine/removing-feat-a/node_modules/x`)).toBe(
      true,
    );
  });

  it("checks out the branch origin already has, not a new one from main's tip", async () => {
    write(`${tree}/a.txt`);
    await git(tree, 'add', 'a.txt');
    await git(tree, 'commit', '-qm', 'a');
    await git(tree, 'push', '-q', 'origin', 'HEAD:refs/heads/feat/remote');
    expect(await worktree(root, ['add', 'feat/remote'])).toMatchObject({ code: 0 });
    expect(existsSync(`${root}/.claude/worktrees/feat-remote/a.txt`)).toBe(true);

    // A local branch that is called like it does not stand in for it.
    await git(root, 'push', '-q', 'origin', 'feat/a:refs/heads/feat/twin');
    await git(root, 'branch', 'origin/feat/twin', 'origin/main');
    expect(await worktree(root, ['add', 'feat/twin'])).toMatchObject({ code: 0 });
    expect(existsSync(`${root}/.claude/worktrees/feat-twin/a.txt`)).toBe(true);
  });

  it('list asks git once about commits, and not about those of a worktree that stays anyway', async () => {
    for (const name of ['b', 'c', 'd'])
      await git(root, 'worktree', 'add', '-q', '-b', name, `${tree}-${name}`, 'origin/main');
    write(`${tree}-d/new.txt`);
    await git(`${tree}-b`, 'checkout', '-q', '--detach');
    await git(`${tree}-b`, 'commit', '-q', '--allow-empty', '-m', 'on no branch');
    write(
      `${base}/bin/git`,
      `#!/bin/sh\ncase "$*" in *rev-list*|*'log -g --format=%H HEAD') echo "$PWD" >> "${base}/asked";; esac\nexec ${Bun.which('git')} "$@"\n`,
    );
    chmodSync(`${base}/bin/git`, 0o755);
    const { code, stdout } = await worktree(root, ['list']);
    expect(code).toBe(0);
    const [a, b, c, d] = stdout.split(/^\.claude/m).slice(1);
    expect([a, c]).toEqual([expect.stringContaining('can go'), expect.stringContaining('can go')]);
    expect(b).toMatch(/1 commit.* on no branch or tag: \w+ on no branch/);
    expect(d).toContain('untracked files: new.txt');
    const asked = readFileSync(`${base}/asked`, 'utf8').trim().split('\n');
    expect(asked).toEqual([tree, `${tree}-b`, `${tree}-c`, root]);
  });
});
