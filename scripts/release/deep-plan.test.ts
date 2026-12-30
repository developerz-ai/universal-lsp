import { describe, expect, it } from 'bun:test';
import { chmodSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { deepJobs } from '../lib/deep.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import type { CheckRun } from './ci-passed.ts';
import { provenBy } from './deep-plan.ts';

const done = (conclusion: string): CheckRun => ({ status: 'completed', conclusion });

describe('what proves the code of a deep run', () => {
  const proof = (runs: Record<string, CheckRun[]>) =>
    provenBy(Object.keys(runs), async (sha) => runs[sha] ?? []);

  it('is a green run of a commit with the same code', async () => {
    expect(await proof({ tag: [], main: [done('success')] })).toBe('main');
    expect(await proof({ tag: [done('success')], main: [] })).toBe('tag');
    // Run again after a flake.
    expect(await proof({ tag: [], main: [done('failure'), done('success')] })).toBe('main');
  });

  it('is none that was red, cancelled, or is not over', async () => {
    const running = { status: 'in_progress', conclusion: null };
    for (const runs of [[], [done('failure')], [done('cancelled')], [done('skipped')], [running]])
      expect(await proof({ tag: [], main: runs })).toBeUndefined();
  });
});

describe('deep-plan.ts', () => {
  /** Its outputs at this checkout's commit, where every commit has a check that ended so. */
  async function plan(conclusion: string) {
    using scratch = scratchDir('ulsp-deep-plan-');
    writeFileSync(
      join(scratch.dir, 'gh'),
      `#!/bin/sh\necho "$*" >> "${scratch.dir}/calls"\necho '[{"status":"completed","conclusion":"${conclusion}"}]'\n`,
    );
    chmodSync(join(scratch.dir, 'gh'), 0o755);
    // A history of its own: CI checks this one out one commit deep.
    const repo = join(scratch.dir, 'repo');
    const git = async (...argv: string[]) => {
      const who = [
        '-c',
        'user.name=t',
        '-c',
        'user.email=t@localhost',
        '-c',
        'commit.gpgsign=false',
      ];
      const ended = await run(['git', ...who, ...argv], REPO_ROOT, {
        ...process.env,
        GIT_DIR: join(repo, '.git'),
        GIT_WORK_TREE: repo,
      });
      if (ended.code !== 0) throw new Error(`git ${argv.join(' ')}: ${ended.stderr}`);
      return ended.stdout.trim();
    };
    await Bun.write(join(repo, 'engine/a.cpp'), 'int a;\n');
    await git('init', '-q');
    await git('add', '-A');
    await git('commit', '-qm', 'first');
    await Bun.write(join(repo, 'engine/a.cpp'), 'int b;\n');
    await git('commit', '-qam', 'second');
    const sha = await git('rev-parse', 'HEAD');
    const output = join(scratch.dir, 'output');
    const argv = ['bun', 'run', 'scripts/release/deep-plan.ts', '--sha', sha];
    const result = await run(argv, REPO_ROOT, {
      ...process.env,
      PATH: `${scratch.dir}:${process.env.PATH}`,
      GIT_DIR: join(repo, '.git'),
      GITHUB_REPOSITORY: 'some/repo',
      GITHUB_OUTPUT: output,
    });
    expect(result.code).toBe(0);
    return {
      sha,
      calls: await Bun.file(`${scratch.dir}/calls`).text(),
      out: await Bun.file(output).text(),
    };
  }

  it('hands the workflow every job, and whose run proved them already', async () => {
    const jobs = `jobs=${JSON.stringify(deepJobs())}\n`;
    const red = await plan('failure');
    expect(red.out).toBe(`${jobs}proven=\n`);
    expect(red.calls).toContain(`commits/${red.sha}/check-runs?check_name=Deep%20checks`);
    const green = await plan('success');
    expect(green.out).toBe(`${jobs}proven=${green.sha}\n`);
  });

  it('refuses what is no commit', async () => {
    const argv = ['bun', 'run', 'scripts/release/deep-plan.ts', '--sha', 'main'];
    const result = await run(argv, REPO_ROOT, { ...process.env, GITHUB_REPOSITORY: 'some/repo' });
    expect(result).toMatchObject({ code: 2 });
    expect(result.stderr).toContain("--sha 'main' is not a full commit SHA");
  });
});
