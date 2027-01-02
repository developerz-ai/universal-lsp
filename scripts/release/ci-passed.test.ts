import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';
import { changesOf } from '../lib/changelog.ts';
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
  /** What release-please writes for a version. */
  const versions = (v: string) => ({
    '.release-please-manifest.json': `{".": "${v}"}`,
    'CHANGELOG.md': `# Changelog\n\n- [${v}]\n`,
    [changesOf(v)]: `## ${v}\n`,
    'CMakeLists.txt': `project(x VERSION ${v}) # x-release-please-version\n`,
  });

  /** A repository in `dir` at version 0.1.0, and what commits these files there. */
  async function history(dir: string) {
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
    await git('init', '-q');
    await commit({
      ...versions('0.1.0'),
      'release-please-config.json': '{"packages": {".": {"extra-files": ["CMakeLists.txt"]}}}',
    });
    return commit;
  }

  it('go from the tag down to the last one CI built and tested', async () => {
    using scratch = scratchDir('ulsp-ci-passed-');
    const { dir } = scratch;
    const commit = await history(dir);
    const engine = await commit({ 'engine/src/a.cpp': 'int a;\n' });
    const script = await commit({ 'scripts/qa/a.ts': 'a\n' });
    const docs = await commit({ 'docs/a.md': 'a\n' });
    const release = await commit(versions('0.2.0'));
    expect(await commitsToJudge(release, dir)).toEqual([release, docs, script, engine]);
    expect(await commitsToJudge(engine, dir)).toEqual([engine]);
    // More than a version: CI built it, so it speaks for itself.
    const more = await commit({ 'CMakeLists.txt': 'project(y VERSION 0.2.0)\n' });
    expect(await commitsToJudge(more, dir)).toEqual([more]);
    // The history ends: nothing under the tag was ever built.
    await expect(commitsToJudge('0'.repeat(40), dir)).rejects.toThrow(
      'Fix: fetch the full history',
    );
  });

  it('go for the deep checks from a tag to the commit it was made on, over a release and nothing else', async () => {
    using scratch = scratchDir('ulsp-ci-passed-');
    const { dir } = scratch;
    const commit = await history(dir);
    const checked = await commit({ 'engine/src/a.cpp': 'int a;\n' });
    const tag = await commit(versions('0.2.0'));
    expect(await sameToDeepChecks(tag, dir)).toEqual([tag, checked]);
    // Two releases in a row, as after one that did not build.
    const next = await commit(versions('0.2.1'));
    expect(await sameToDeepChecks(next, dir)).toEqual([next, tag, checked]);
    // Whatever else a commit has, also beside a version: its own run has to be green.
    let minor = 3;
    for (const more of [
      { 'engine/src/a.cpp': 'int b;\n' },
      { 'scripts/qa/a.ts': 'a\n' },
      { 'docs/a.md': 'a\n' },
      { [changesOf('0.0.9')]: 'a\n' },
      { 'README.md': 'a\n' },
      { 'CMakeLists.txt': 'project(x VERSION 0.9.0 LANGUAGES C) # x-release-please-version\n' },
    ]) {
      const beside = await commit({ ...versions(`0.${minor++}.0`), ...more });
      expect({ more, same: await sameToDeepChecks(beside, dir) }).toEqual({ more, same: [beside] });
      const [[path, text] = ['', '']] = Object.entries(more);
      const alone = await commit({ [path]: `${text}\n` });
      expect({ more, same: await sameToDeepChecks(alone, dir) }).toEqual({ more, same: [alone] });
      const above = await commit(versions(`0.${minor++}.0`));
      expect((await sameToDeepChecks(above, dir)).slice(0, 2)).toEqual(
        path === 'CMakeLists.txt' ? [above] : [above, alone],
      );
    }
  });
});
