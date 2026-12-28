import { afterAll, beforeAll, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { type Fixture, fixture } from './lib/fixture.ts';
import { REPO_ROOT } from './lib/git.ts';
import { PINNED_CLANG_TIDY } from './lib/prereqs.ts';
import { importClosure } from './lib/script-imports.ts';

/**
 * The driver itself, as CI's `tidy` job runs it, over a small repository and a clang-tidy that
 * only notes what it was asked to lint.
 */
const SOURCES = ['engine/src/a.cpp', 'engine/src/b.cpp'];
let repo: Fixture;
/** Outside the repository: a file that appears in it is a change of the tree. */
let outside: Fixture;

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

const git = async (...args: string[]) => {
  const as = ['-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'gc.auto=0'];
  const res = await run(['git', ...as, ...args], repo.root);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
};
const commit = async (files: Record<string, string>) => {
  for (const [path, text] of Object.entries(files)) await Bun.write(`${repo.root}/${path}`, text);
  await git('add', '-A');
  await git('commit', '-q', '-m', 'work');
};

beforeAll(async () => {
  outside = await fixture({
    [PINNED_CLANG_TIDY]: `#!/bin/sh
for arg; do case "$arg" in engine/*) echo "$arg" >> "$(dirname "$0")/linted" ;; esac; done
`,
    // The file system's clock ahead of the script's, as it is by a fraction of a millisecond.
    'behind.ts': 'const now = Date.now;\nDate.now = () => now() - 20;\n',
  });
  chmodSync(`${outside.root}/${PINNED_CLANG_TIDY}`, 0o755);
  const kept = [...(await importClosure(REPO_ROOT, ['scripts/tidy.ts'])), '.clang-tidy'];
  const texts = kept.map(async (path) => [path, await Bun.file(`${REPO_ROOT}/${path}`).text()]);
  repo = await fixture({
    ...Object.fromEntries(await Promise.all(texts)),
    'scripts/lib/tidy-costs.json': JSON.stringify({ 'engine/src/a.cpp': 900 }),
    '.gitignore': '/build/\n',
    'CMakePresets.json': '{}\n',
    ...Object.fromEntries(SOURCES.map((path) => [path, 'int x;\n'])),
  });
  const directory = `${repo.root}/build/dev`;
  const commands = SOURCES.map((path) => `${repo.root}/${path}`).map((file) => ({
    directory,
    file,
    arguments: ['c++', '-c', file],
  }));
  await Bun.write(`${directory}/compile_commands.json`, JSON.stringify(commands));
  await git('init', '-q', '-b', 'main');
  await commit({});
  await git('switch', '-q', '-c', 'work');
});
afterAll(() => {
  repo.dispose();
  outside.dispose();
});

const driver = async (args: string[], env: Record<string, string>) => {
  const argv = ['bun', '--preload', `${outside.root}/behind.ts`, 'scripts/tidy.ts', ...args];
  const path = `${outside.root}:${process.env.PATH}`;
  const done = await run(argv, repo.root, { ...process.env, PATH: path, BASE_REF: 'main', ...env });
  expect({ args, code: done.code, err: done.stderr }).toEqual({ args, code: 0, err: '' });
};

/** The outputs of `detect`'s plan of what the branch changes. */
async function plan() {
  const output = `${outside.root}/output`;
  await Bun.write(output, '');
  await driver(['--changed', '--plan'], { GITHUB_OUTPUT: output });
  const written = (await Bun.file(output).text()).trim().split('\n');
  const outputs = Object.fromEntries(written.map((line) => line.split(/=(.*)/, 2)));
  return { shards: JSON.parse(outputs.tidy_shards) as string[], stale: outputs.tidy_stale };
}

/** Plans it and runs its shards: what was planned, and what clang-tidy was given. */
async function lint() {
  const linted = `${outside.root}/linted`;
  await Bun.write(linted, '');
  const { shards, stale } = await plan();
  for (const shard of shards)
    await driver(['--changed', '--shard', shard, '--enforced'], { TIDY_STALE: stale });
  return { shards, linted: (await Bun.file(linted).text()).split('\n').filter(Boolean).sort() };
}

describe('clang-tidy over a pull request that changes its driver', () => {
  it('refuses to plan for a number of jobs that did not arrive', async () => {
    await commit({ 'engine/src/a.cpp': 'int y;\n' });
    const env = { ...process.env, BASE_REF: 'main', TIDY_MOST: '', TIDY_MOST_NARROW: '' };
    const done = await run(['bun', 'scripts/tidy.ts', '--changed', '--plan'], repo.root, env);
    expect(done.code).toBe(1);
    expect(done.stderr).toContain("TIDY_MOST_NARROW='' is no number of jobs");
  });

  it('lints every source once, in the shards that takes, and replays them on the next push', async () => {
    const path = 'scripts/lib/affected.ts';
    const text = await Bun.file(`${REPO_ROOT}/${path}`).text();
    await commit({ [path]: `${text}// One.\n` });
    expect(await lint()).toEqual({ shards: ['1/2', '2/2'], linted: SOURCES });
    // Nothing a verdict was made from has changed. One shard, planned for the replay, once
    // threw all 829 away and linted them again until its job was stopped after 25 minutes: the
    // compile database, which it had just written itself, had "changed during the run".
    await commit({ [path]: `${text}// Two.\n` });
    expect(await lint()).toEqual({ shards: ['1/1'], linted: [] });
    // How the code is built has: that is the whole lint again, and planned as one.
    await commit({ 'CMakePresets.json': '{ "version": 6 }\n' });
    expect((await plan()).shards).toEqual(['1/2', '2/2']);
  });
});

describe('clang-tidy over files by name', () => {
  it('lints them in a worktree that never built, with the flags of a checkout that did', async () => {
    const at = '.claude/worktrees/unbuilt';
    await git('worktree', 'add', '-q', '--detach', at);
    const linted = `${outside.root}/linted`;
    await Bun.write(linted, '');
    const path = `${outside.root}:${process.env.PATH}`;
    const tidy = (...args: string[]) =>
      run(['bun', 'scripts/tidy.ts', ...args], `${repo.root}/${at}`, {
        ...process.env,
        PATH: path,
        BASE_REF: 'main',
        BIN_DEV_CWD: `${repo.root}/${at}/engine`,
      });
    const done = await tidy('--files', 'src/b.cpp', '../.clang-tidy');
    expect(done).toMatchObject({ code: 0 });
    expect(done.stdout).toContain('with the flags of ../../../build/dev');
    expect(done.stderr).toContain('not linted');
    expect(await Bun.file(linted).text()).toBe('engine/src/b.cpp\n');
    const database = `${repo.root}/${at}/build/dev/tidy-db/compile_commands.json`;
    expect(await Bun.file(database).text()).not.toContain(`"${repo.root}/engine/`);

    expect((await tidy('--files', 'src/typo.cpp')).stderr).toContain('engine/src/typo.cpp is not');
    // What a change reaches is its own build's to say.
    const reach = await tidy('--changed');
    expect(reach).toMatchObject({ code: 1 });
    expect(reach.stderr).toContain('Fix: bin/dev tidy');
  });
});
