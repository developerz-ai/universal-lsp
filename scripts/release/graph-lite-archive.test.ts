import { describe, expect, it } from 'bun:test';
import { statSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT, trackedFiles } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { ArchiveError, pack } from './graph-lite-archive.ts';

/**
 * What goes into graph-lite's archive. That it builds, alone and vendored, is the gate's and
 * CI's own step: it compiles the library twice.
 */
describe("graph-lite's release archive", () => {
  const time = new Date('2026-02-03T04:05:06Z');

  it('has each file under one directory of its name, as of the time given', async () => {
    using scratch = scratchDir('graph-lite-archive-test-');
    const archive = join(scratch.dir, 'dist/graph-lite-v1.2.3.tar.gz');
    const files = ['graph-lite/LICENSE', 'graph-lite/third_party/xxhash/xxhash.h'];
    await pack(archive, files, time);
    const listed = await run(['tar', '-tzf', archive], scratch.dir);
    const packed = ['graph-lite-v1.2.3/LICENSE', 'graph-lite-v1.2.3/third_party/xxhash/xxhash.h'];
    expect(listed.stdout.trim().split(/\r?\n/)).toEqual(packed);
    expect((await run(['tar', '-xzf', archive], scratch.dir)).code).toBe(0);
    for (const file of packed) expect(statSync(join(scratch.dir, file)).mtime).toEqual(time);
    // Nothing else in it tells when it was made: a second one is the same to the byte.
    const again = join(scratch.dir, 'again/graph-lite-v1.2.3.tar.gz');
    await pack(again, files, time);
    expect(await Bun.file(again).bytes()).toEqual(await Bun.file(archive).bytes());
  });

  it('is refused under a name that is no archive', async () => {
    await expect(pack('/nowhere/graph-lite.zip', [], time)).rejects.toThrow(ArchiveError);
  });

  it('is the one that release.yml publishes: no step packs another', async () => {
    const text = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();
    const { jobs } = Bun.YAML.parse(text) as {
      jobs: Record<string, { steps?: Array<{ run?: string; with?: Record<string, string> }> }>;
    };
    const steps = jobs['graph-lite']?.steps ?? [];
    const packs = steps.filter((step) => /\btar\b|dist\//.test(step.run ?? ''));
    expect(packs.map((step) => step.run)).toEqual([
      'bun run scripts/release/graph-lite-archive.ts "dist/$' + '{REF_NAME}.tar.gz"',
    ]);
    expect(steps.at(-1)?.with?.path).toBe('dist/*.tar.gz');
  });

  it('names no target of this repository in the build that an embedder gets', async () => {
    const builds = (await trackedFiles(['graph-lite'])).filter((file) =>
      /CMakeLists\.txt$|\.cmake$/.test(file),
    );
    expect(builds).toContain('graph-lite/CMakeLists.txt');
    for (const file of builds) {
      const code = (await Bun.file(`${REPO_ROOT}/${file}`).text()).replace(/#.*$/gm, '');
      expect({ file, named: code.match(/\bulsp\w*/gi) }).toEqual({ file, named: null });
    }
  });
});
