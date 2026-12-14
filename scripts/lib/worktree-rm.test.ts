import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readdirSync,
  readFileSync,
  realpathSync,
  renameSync,
  rmSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import { HELD_ENV, lockTree } from './tree-lock.ts';
import {
  disposable,
  dispose,
  findWorktree,
  inUse,
  ownWorktrees,
  workingDirs,
} from './worktree-rm.ts';

setDefaultTimeout(60_000);

/** What tells a build tree: the cache CMake wrote for it. */
const configure = (dir: string) =>
  write(
    `${dir}/CMakeCache.txt`,
    `# This is the CMakeCache file.\n# For build in directory: ${dir}\n`,
  );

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

const reason = async () => {
  const { main, own } = await ownWorktrees(root);
  const wt = findWorktree(main, own, 'feat-a');
  if (typeof wt === 'string') throw new Error(wt);
  return inUse(root, wt, workingDirs());
};

describe('a worktree in use', () => {
  it('is one that somebody works in, or locked', async () => {
    if (process.platform === 'linux') {
      mkdirSync(`${tree}/docs`, { recursive: true });
      const shell = Bun.spawn(['sleep', '60'], { cwd: `${tree}/docs` });
      try {
        expect(await reason()).toBe(`a process works inside it (pid ${shell.pid})`);
      } finally {
        shell.kill();
        await shell.exited;
      }
    }
    expect(await reason()).toBeNull();
    await git(root, 'worktree', 'lock', '--reason', 'agent 7', tree);
    expect(await reason()).toBe('it is locked (agent 7)');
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

  const HOME = '.claude/worktrees';
  const ASIDE = '.claude/worktrees-quarantine';

  it('adds from main, and lists what is there', async () => {
    expect(await worktree(root, ['add', 'fix/b'])).toMatchObject({ code: 0 });
    const dir = `${root}/${HOME}/fix-b`;
    expect(await git(dir, 'rev-parse', 'HEAD')).toBe(await git(root, 'rev-parse', 'origin/main'));
    expect((await worktree(root, ['add', 'fix/b'])).stderr).toContain('exists already');
    expect((await worktree(root, ['add', 'bad..name'])).stderr).toContain('not a branch name');
    await git(root, 'worktree', 'lock', dir);
    const { stdout } = await worktree(root, ['list']);
    expect(stdout).toContain(`${HOME}/feat-a  feat/a  not in use`);
    expect(stdout).toContain(`${HOME}/fix-b  fix/b  it is locked`);
  });

  it('rm deletes what a tool makes again, and loses no file and no commit', async () => {
    // Everything git would drop, or never mention: each of them the only copy.
    await git(tree, 'checkout', '-q', '--detach');
    await git(tree, 'commit', '-q', '--allow-empty', '-m', 'on no branch');
    const commit = await git(tree, 'rev-parse', 'HEAD');
    await git(tree, 'checkout', '-q', 'feat/a');
    await git(tree, 'update-index', '--assume-unchanged', '.gitignore');
    const kept = [
      '.gitignore',
      'CMakePresets.json',
      'new.txt',
      '.env',
      'tmp/plan.md',
      'build/a.md',
    ];
    for (const path of kept) write(`${tree}/${path}`, `only copy: ${path}`);
    configure(`${tree}/build/dev`);
    const gone = ['build/dev', 'node_modules', '.cache/clangd'];
    for (const dir of gone) write(`${tree}/${dir}/plan.md`);
    const to = `${root}/${ASIDE}/feat-a`;

    const dry = await worktree(root, ['rm', 'feat-a', '--dry-run']);
    expect(dry).toMatchObject({ code: 0 });
    for (const dir of gone) {
      expect(dry.stdout).toContain(`would delete ${tree}/${dir}, with everything in it`);
      expect(existsSync(`${tree}/${dir}/plan.md`)).toBe(true);
    }
    expect(existsSync(`${tree}/tmp/locks`)).toBe(false);

    const done = await worktree(root, ['rm', 'feat/a']);
    expect(done).toMatchObject({ code: 0 });
    expect(done.stdout).toContain(`will delete ${tree}/build/dev, with everything in it`);
    expect(done.stdout).toContain(`moved ${tree} to ${to}`);
    expect(done.stdout).toContain('changed, untracked and other ignored files are all kept');
    expect(done.stdout).toContain(`git worktree remove --force ${to}`);
    expect(existsSync(tree)).toBe(false);
    for (const path of kept)
      expect(readFileSync(`${to}/${path}`, 'utf8')).toBe(`only copy: ${path}`);
    for (const dir of gone) expect(existsSync(`${to}/${dir}`)).toBe(false);
    expect(await git(to, 'log', '-g', '--format=%H', 'HEAD')).toContain(commit);
    await git(root, 'show-ref', '--verify', 'refs/heads/feat/a');

    expect((await worktree(root, ['list'])).stdout).toContain(`${ASIDE}/feat-a  feat/a  put aside`);
    const again = await worktree(root, ['rm', 'feat-a']);
    expect(again.code).toBe(1);
    expect(again.stderr).toContain(`is put aside already; to delete it for good`);
    expect(existsSync(to)).toBe(true);
  });

  it('rm follows no link, and leaves a tree that was configured elsewhere', async () => {
    const outside = `${base}/outside`;
    write(`${outside}/clangd/index`);
    configure(`${outside}/dev`);
    symlinkSync(outside, `${tree}/.cache`);
    symlinkSync(outside, `${tree}/node_modules`);
    symlinkSync(outside, `${tree}/build`);
    expect(await disposable(tree)).toEqual([]);
    rmSync(`${tree}/build`);
    cpSync(`${outside}/dev`, `${tree}/build/dev`, { recursive: true });
    expect(await disposable(tree)).toEqual([]);
  });

  it('rm deletes no directory that was replaced since it was chosen', async () => {
    write(`${tree}/.cache/clangd/index`);
    const [clangd] = await disposable(tree);
    if (clangd === undefined) throw new Error('.cache/clangd was not found');
    const outside = `${base}/outside`;
    renameSync(`${tree}/.cache`, outside);
    symlinkSync(outside, `${tree}/.cache`);
    expect(() => dispose(tree, clangd)).toThrow('is not the directory it was');
    rmSync(`${tree}/.cache`);
    write(`${tree}/.cache/clangd/plan.md`);
    expect(() => dispose(tree, clangd)).toThrow('is not the directory it was');
    expect(existsSync(`${outside}/clangd/index`)).toBe(true);
    expect(existsSync(`${tree}/.cache/clangd/plan.md`)).toBe(true);
  });

  it('rm moves a directory that holds a tracked file with the rest', async () => {
    for (const dir of ['build/dev', 'build/asan', 'node_modules']) write(`${tree}/${dir}/x.txt`);
    for (const name of ['dev', 'asan']) configure(`${tree}/build/${name}`);
    await git(tree, 'add', '-f', 'build/dev/x.txt', 'node_modules/x.txt');
    expect(await worktree(root, ['rm', 'feat-a'])).toMatchObject({ code: 0 });
    const to = `${root}/${ASIDE}/feat-a`;
    expect(existsSync(`${to}/build/dev/x.txt`)).toBe(true);
    expect(existsSync(`${to}/node_modules/x.txt`)).toBe(true);
    expect(existsSync(`${to}/build/asan`)).toBe(false);
  });

  it('a directory git tracks is not disposable, whatever the name of the file or the link', async () => {
    configure(`${tree}/build/dev`);
    await git(tree, 'config', 'core.quotePath', 'true');
    write(`${tree}/build/dev/é.txt`); // git prints it in quotes, unless asked for NULs
    symlinkSync('elsewhere', `${tree}/node_modules`);
    await git(tree, 'add', '-f', 'build/dev/é.txt', 'node_modules');
    rmSync(`${tree}/node_modules`);
    write(`${tree}/node_modules/only-copy.txt`);
    expect(await disposable(tree)).toEqual([]);

    // Some disks know one directory by many spellings (`Node_Modules`). A link stands in.
    await git(tree, 'rm', '-q', '--cached', 'node_modules');
    expect((await disposable(tree)).map(({ dir }) => dir)).toEqual(['node_modules']);
    const blob = (await git(tree, 'hash-object', '-w', 'build/dev/é.txt')).trim();
    await git(tree, 'update-index', '--add', '--cacheinfo', `100644,${blob},Spelled/a.txt`);
    write(`${tree}/node_modules/pkg/lib/a.txt`);
    write(`${tree}/elsewhere/a.txt`);
    symlinkSync('../elsewhere', `${tree}/node_modules/out`);
    mkdirSync(`${base}/far`);
    symlinkSync(`${tree}/node_modules/pkg/lib`, `${base}/far/link`);
    symlinkSync('round/../loop', `${tree}/loop`); // leads to itself
    mkdirSync(`${tree}/round`);
    // To it, below it, and through it to a place outside.
    const targets = ['node_modules', 'node_modules/pkg/lib', 'node_modules/out'];
    for (const target of [...targets, `${base}/far/link/../lib`]) {
      symlinkSync(target, `${tree}/Spelled`);
      expect(await disposable(tree)).toEqual([]);
      rmSync(`${tree}/Spelled`);
    }

    await git(tree, 'add', '-f', 'loop');
    // A tracked path that leaves it through a link.
    await git(tree, 'update-index', '--force-remove', 'Spelled/a.txt');
    expect(await disposable(tree)).toHaveLength(1);
    await git(
      tree,
      'update-index',
      '--add',
      '--cacheinfo',
      `100644,${blob},node_modules/out/a.txt`,
    );
    expect(await disposable(tree)).toEqual([]);
  });

  it('rm deletes nothing when the move fails', async () => {
    configure(`${tree}/build/dev`);
    write(`${tree}/node_modules/x.js`);
    mkdirSync(`${base}/shared`);
    symlinkSync(`${base}/shared`, `${root}/${ASIDE}`);
    const failed = await worktree(root, ['rm', 'feat-a']);
    expect(failed.code).toBe(1);
    expect(failed.stderr).toContain(`${tree} stays, and nothing was deleted`);
    expect(existsSync(`${tree}/build/dev/CMakeCache.txt`)).toBe(true);
    expect(existsSync(`${tree}/node_modules/x.js`)).toBe(true);
  });

  it('rm says where everything is when a deletion fails after the move', async () => {
    if (!process.getuid?.()) return; // Nothing stops root, and Windows has no such mode.
    configure(`${tree}/build/dev`);
    write(`${tree}/build/dev/stuck/a.o`);
    write(`${tree}/node_modules/x.js`);
    chmodSync(`${tree}/build/dev/stuck`, 0o500);
    const result = await worktree(root, ['rm', 'feat-a']);
    const to = `${root}/${ASIDE}/feat-a`;
    for (const name of readdirSync(`${to}/build`)) chmodSync(`${to}/build/${name}/stuck`, 0o700);
    expect(result.code).toBe(1);
    expect(result.stdout).toContain(`moved ${tree} to ${to}`);
    expect(result.stderr).toContain(`could not delete ${to}/build/dev: `);
    expect(result.stderr).toContain('Nothing else is lost');
    expect(existsSync(`${to}/node_modules`)).toBe(false);
    expect(existsSync(`${to}/CMakePresets.json`)).toBe(true);
  });

  it('rm deletes nothing when the place to move to is taken, or it runs from inside', async () => {
    configure(`${tree}/build/dev`);
    write(`${root}/${ASIDE}/feat-a/earlier.txt`);
    const taken = await worktree(root, ['rm', 'feat-a']);
    expect(taken.code).toBe(1);
    expect(taken.stderr).toContain(`${ASIDE}/feat-a exists already`);
    expect((await worktree(tree, ['rm', 'feat-a'])).stderr).toContain('runs from inside it');
    expect(existsSync(`${tree}/build/dev/CMakeCache.txt`)).toBe(true);
    expect(existsSync(`${root}/${ASIDE}/feat-a/earlier.txt`)).toBe(true);
  });

  it('refuses while a first build runs there, before there is any tree', async () => {
    const inherited = process.env[HELD_ENV];
    const build = await lockTree('dev', 'bin/dev build', tree);
    try {
      write(`${tree}/node_modules/x.js`);
      const refused = await worktree(root, ['rm', 'feat-a']);
      expect(refused.code).toBe(1);
      expect(refused.stderr).toContain('build/dev is in use by pid');
      expect(existsSync(`${tree}/node_modules/x.js`)).toBe(true);
    } finally {
      build[Symbol.dispose]();
      process.env[HELD_ENV] = inherited ?? '';
    }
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
});
