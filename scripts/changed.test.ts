import { afterAll, beforeAll, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { type Fixture, fixture } from './lib/fixture.ts';
import { REPO_ROOT } from './lib/git.ts';
import { importClosure } from './lib/script-imports.ts';
import { VERIFIED_PREFIX } from './lib/verified-tree.ts';

/**
 * The detector itself, over a real repository and a `gh` that answers for GitHub: a pull request
 * whose first push named a source of Windows's, and the lanes its second one gets. Everything it
 * calls has its own tests, and a wrong tree or list handed from one to the other skips a lane
 * with nothing red to show for it.
 */
const WINDOWS = 'engine/src/daemon/socket_win.cpp';
const PLANNER = 'scripts/lib/ci-plan.ts';
const LISTS = 'engine/CMakeLists.txt';
const HEAD = { ref: 'feat/a', repo: { id: 1 } };
let repo: Fixture;
/** The commit of the first push. */
let first: string;

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

const git = async (...args: string[]) => {
  const as = ['-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'gc.auto=0'];
  const res = await run(['git', ...as, ...args], repo.root);
  if (res.code !== 0) throw new Error(`git ${args.join(' ')}: ${res.stderr}`);
  return res.stdout.trim();
};
const commit = async (files: Record<string, string>) => {
  for (const [path, text] of Object.entries(files)) await Bun.write(`${repo.root}/${path}`, text);
  await git('add', '-A');
  await git('commit', '-q', '-m', 'work');
  return git('rev-parse', 'HEAD');
};
/** What the `gh` of this test answers. */
const answer = (name: string, json: unknown) =>
  Bun.write(`${repo.root}/answers/${name}`, JSON.stringify(json));
/** What GitHub checks out for `head`: its merge into `base`. */
const merge = async (base: string, head: string) => {
  await git('switch', '-q', '--detach', base);
  await git('merge', '-q', '--no-ff', '-m', 'merge', head);
};

beforeAll(async () => {
  const scripts = await importClosure(REPO_ROOT, ['scripts/changed.ts']);
  const texts = scripts.map(async (path) => [path, await Bun.file(`${REPO_ROOT}/${path}`).text()]);
  repo = await fixture({
    ...Object.fromEntries(await Promise.all(texts)),
    '.gitignore': 'answers/\n',
    [LISTS]: 'add_library(ulsp_engine a.cpp)\n',
    'answers/gh': `#!/bin/sh
case "$2" in
  graphql) cat answers/pulls ;;
  repos/o/r/actions/workflows/ci.yml/runs*) cat answers/runs ;;
  repos/o/r/actions/runs/1/artifacts*) cat answers/artifacts ;;
  *) exit 9 ;;
esac
`,
  });
  chmodSync(`${repo.root}/answers/gh`, 0o755);
  await git('init', '-q', '-b', 'main');
  await commit({});
  await git('switch', '-q', '-c', 'first');
  first = await commit({ [WINDOWS]: 'int w;\n' });
  // Main went on: a merge into it is another tree than the branch's own.
  await git('switch', '-q', 'main');
  await commit({ 'docs/main.md': 'x\n' });
  await merge('main', first);
  const judged = `${await git('rev-parse', 'HEAD^{tree}')}-${await git('rev-parse', 'main')}`;
  await answer('artifacts', { artifacts: [{ name: `${VERIFIED_PREFIX}${judged}` }] });
  const node = { number: 7, baseRefName: 'main', headRepository: { databaseId: 1 } };
  const nodes = [{ ...node, timelineItems: { filteredCount: 0 } }];
  await answer('pulls', { data: { repository: { pullRequests: { totalCount: 1, nodes } } } });
  const base = { ref: 'main', repo: { id: 1, default_branch: 'main' } };
  await answer('event', { pull_request: { number: 7, head: HEAD, base } });
});
afterAll(() => repo.dispose());

/** The lanes of a push that adds `files` to `on`, after a first one that ended as `conclusion`. */
async function lanes(
  files: Record<string, string>,
  { conclusion = 'success', on = 'first', base = 'main' } = {},
) {
  const from = { head_branch: HEAD.ref, head_repository: HEAD.repo, status: 'completed' };
  await answer('runs', { workflow_runs: [{ ...from, id: 1, head_sha: first, conclusion }] });
  await git('switch', '-q', '--detach', on);
  await merge(base, await commit(files));
  const output = `${repo.root}/answers/output`;
  await Bun.write(output, '');
  const done = await run(['bun', 'run', 'scripts/changed.ts'], repo.root, {
    ...process.env,
    PATH: `${repo.root}/answers:${process.env.PATH}`,
    BASE_REF: base,
    GITHUB_OUTPUT: output,
    GITHUB_EVENT_NAME: 'pull_request',
    GITHUB_EVENT_PATH: `${repo.root}/answers/event`,
    GITHUB_REPOSITORY: 'o/r',
    GITHUB_RUN_ID: '2',
  });
  expect({ code: done.code, err: done.stderr }).toEqual({ code: 0, err: '' });
  const written = (await Bun.file(output).text()).trim().split('\n');
  const outputs = Object.fromEntries(written.map((line) => line.split(/=(.*)/, 2)));
  const cells = JSON.parse(outputs.portability_narrow ?? '') as Array<{ runner: string }>;
  // Which systems, not how many jobs share each one's suites (SHARDS, scripts/lib/ci-plan.ts).
  return { build: outputs.build_needed, cells: [...new Set(cells.map(({ runner }) => runner))] };
}

const SOURCE = { 'engine/src/index/a.cpp': 'int a;\n' };

describe('the lanes of a later push', () => {
  it('are those of what it adds to a tree that passed', async () => {
    expect(await lanes(SOURCE)).toEqual({ build: 'true', cells: [] });
    expect(await lanes({ 'docs/spec.md': 'x\n' })).toEqual({ build: 'false', cells: [] });
    // A CMakeLists.txt is read on both sides: one more source is no rule, a flag is one.
    const more = { [LISTS]: 'add_library(ulsp_engine a.cpp b.cpp)\n' };
    expect(await lanes(more)).toEqual({ build: 'true', cells: [] });
    const flag = { [LISTS]: 'add_library(ulsp_engine a.cpp)\nadd_compile_options(-O1)\n' };
    expect((await lanes(flag)).cells).toEqual(['macos-15', 'windows-2025']);
  });

  it('are those of the whole pull request when no such tree is there', async () => {
    const whole = { build: 'true', cells: ['windows-2025'] };
    expect(await lanes(SOURCE, { conclusion: 'failure' })).toEqual(whole);
    // Pushed over: the head no longer holds the commit that passed.
    expect(await lanes({ ...SOURCE, [WINDOWS]: 'int w;\n' }, { on: 'main' })).toEqual(whole);
    await git('switch', '-q', '-C', 'moved', 'main');
    await commit({ 'docs/other.md': 'x\n' });
    expect(await lanes(SOURCE, { base: 'moved' })).toEqual(whole);
  });

  it('are those of the whole pull request when another planner chose what passed', async () => {
    // The first push may have been green because its planner did not know the file for Windows's.
    const text = await Bun.file(`${REPO_ROOT}/${PLANNER}`).text();
    expect(await lanes({ [PLANNER]: `${text}// Fixed.\n` })).toEqual({
      build: 'true',
      cells: ['windows-2025'],
    });
  });
});
