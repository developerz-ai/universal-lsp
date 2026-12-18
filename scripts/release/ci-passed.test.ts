import { describe, expect, it } from 'bun:test';

import { run } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';
import { commitsToJudge, verdict } from './ci-passed.ts';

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
    const docs = await commit({ 'docs/a.md': 'a\n' });
    const release = await commit(versions('0.2.0'));
    expect(await commitsToJudge(release, dir)).toEqual([release, docs, engine]);
    expect(await commitsToJudge(engine, dir)).toEqual([engine]);
    // More than a version: CI built it, so it speaks for itself.
    const more = await commit({ 'CMakeLists.txt': 'project(y VERSION 0.2.0)\n' });
    expect(await commitsToJudge(more, dir)).toEqual([more]);
    // The history ends: nothing under the tag was ever built.
    await expect(commitsToJudge('0'.repeat(40), dir)).rejects.toThrow(
      'Fix: fetch the full history',
    );
  });
});
