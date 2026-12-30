import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { checkRuns, commitsToJudge, sameToDeepChecks, verdict } from './ci-passed.ts';

const done = (conclusion: string) => ({ status: 'completed', conclusion });
const running = { status: 'in_progress', conclusion: null };

describe('release CI verdict', () => {
  it('passes on any success, a re-run after a flake included', () => {
    expect(verdict([done('success')])).toBe('passed');
    expect(verdict([done('failure'), done('success')])).toBe('passed');
  });

  it('waits while CI has not registered or is still running', () => {
    expect(verdict([])).toBe('pending');
    expect(verdict([running])).toBe('pending');
    expect(verdict([done('failure'), running])).toBe('pending');
  });

  it('fails only when every run finished without success', () => {
    expect(verdict([done('failure')])).toBe('failed');
    expect(verdict([done('cancelled'), done('timed_out')])).toBe('failed');
  });
});

describe('a call that GitHub does not answer', () => {
  /** What is read of a `gh` that fails `times` times and then says that the check passed. */
  async function after(times: number) {
    using scratch = scratchDir('ulsp-ci-passed-');
    const calls = `${scratch.dir}/calls`;
    await Bun.write(calls, '');
    await Bun.write(
      `${scratch.dir}/gh`,
      `#!/bin/sh\necho x >> '${calls}'\n[ "$(wc -l < '${calls}')" -gt ${times} ] || { echo 'HTTP 502' >&2; exit 1; }\n` +
        `echo '[{"status":"completed","conclusion":"success"}]'\n`,
    );
    chmodSync(`${scratch.dir}/gh`, 0o755);
    const path = process.env.PATH;
    process.env.PATH = `${scratch.dir}:${path}`;
    try {
      return await checkRuns('some/repo', 'a'.repeat(40), 'Truth', 0);
    } finally {
      process.env.PATH = path;
    }
  }

  it('is asked again: a release waits for hours, and one 502 is no verdict', async () => {
    expect(await after(4)).toEqual([done('success')]);
  });

  it('ends the wait when it is the fifth in a row', async () => {
    await expect(after(5)).rejects.toThrow('HTTP 502, 5 times in a row');
  });
});

describe('a red verdict', () => {
  it('is said on the page of the release run, with what to do about it', async () => {
    // The builds beside it are green and what follows is skipped: this line is what tells an
    // operator that nothing was released, and why. A job's log is two clicks further.
    using scratch = scratchDir('ulsp-ci-passed-');
    await Bun.write(
      `${scratch.dir}/gh`,
      '#!/bin/sh\necho \'[{"status":"completed","conclusion":"failure"}]\'\n',
    );
    chmodSync(`${scratch.dir}/gh`, 0o755);
    const sha = 'a'.repeat(40);
    const argv = ['bun', 'run', 'scripts/release/ci-passed.ts', '--sha', sha, '--check', 'Truth'];
    const env = {
      ...process.env,
      PATH: `${scratch.dir}:${process.env.PATH}`,
      GITHUB_REPOSITORY: 'some/repo',
      GITHUB_RUN_ID: '42',
    };
    const red = await run(argv, REPO_ROOT, { ...env, GITHUB_ACTIONS: 'true' });
    expect(red.code).toBe(1);
    const said = red.stdout.split('\n').filter((line) => line.startsWith('::error'));
    expect(said).toHaveLength(1);
    expect(said[0]).toStartWith(`::error title=Nothing is released::"Truth" failed on ${sha}`);
    expect(said[0]).toContain('gh run rerun 42 --failed');
    // On a developer's machine it is no annotation.
    const local = await run(argv, REPO_ROOT, { ...env, GITHUB_ACTIONS: '' });
    expect(local.stdout).not.toContain('::error');
    expect(local.stderr).toContain(`"Truth" failed on ${sha}`);
  });
});

describe('the commits a release is judged on', () => {
  it('go from the tag down to the last one CI built and tested', async () => {
    using scratch = scratchDir('ulsp-ci-passed-');
    const { dir } = scratch;
    const git = async (...argv: string[]) => {
      const done = await run(['git', ...argv], dir);
      if (done.code !== 0) throw new Error(`git ${argv.join(' ')}: ${done.stderr}`);
      return done.stdout.trim();
    };
    const commit = async (files: Record<string, string>) => {
      for (const [path, text] of Object.entries(files)) await Bun.write(`${dir}/${path}`, text);
      await git('add', '-A');
      const who = ['-c', 'user.name=t', '-c', 'user.email=t@localhost'];
      await git(...who, '-c', 'commit.gpgsign=false', 'commit', '-qm', 'x');
      return git('rev-parse', 'HEAD');
    };
    const versions = (v: string) => ({
      '.release-please-manifest.json': `{".": "${v}"}`,
      'CMakeLists.txt': `project(x VERSION ${v}) # x-release-please-version\n`,
    });
    await git('init', '-q');
    await commit({
      ...versions('0.1.0'),
      'release-please-config.json': '{"packages": {".": {"extra-files": ["CMakeLists.txt"]}}}',
    });
    const engine = await commit({ 'engine/src/a.cpp': 'int a;\n' });
    const script = await commit({ 'scripts/qa/a.ts': 'a\n' });
    const docs = await commit({ 'docs/a.md': 'a\n' });
    const release = await commit(versions('0.2.0'));
    expect(await commitsToJudge(release, dir)).toEqual([release, docs, script, engine]);
    expect(await commitsToJudge(engine, dir)).toEqual([engine]);
    // The deep checks are made of scripts: one that is another asks another question.
    expect(await sameToDeepChecks(release, dir)).toEqual([release, docs, script]);
    expect(await sameToDeepChecks(script, dir)).toEqual([script]);
    // A second release on top of the first one, with nothing but prose in between.
    const later = await commit({ 'README.md': 'b\n' });
    const next = await commit(versions('0.2.1'));
    expect(await sameToDeepChecks(next, dir)).toEqual([next, later, release, docs, script]);
    // One that the engine is built with is no prose (scripts/lib/affected.ts).
    const embedded = await commit({ 'docs/engine/cli.md': 'c\n' });
    expect(await sameToDeepChecks(embedded, dir)).toEqual([embedded]);
    // More than a version: CI built it, so it speaks for itself.
    const more = await commit({ 'CMakeLists.txt': 'project(y VERSION 0.2.0)\n' });
    expect(await commitsToJudge(more, dir)).toEqual([more]);
    // The history ends: nothing under the tag was ever built.
    await expect(commitsToJudge('0'.repeat(40), dir)).rejects.toThrow(
      'Fix: fetch the full history',
    );
  });
});
