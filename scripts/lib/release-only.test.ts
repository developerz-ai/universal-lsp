import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from './cmd.ts';
import { notReleaseOnly, releaseOnly, type VersionedTree } from './release-only.ts';
import { scratchDir } from './scratch.ts';

const CONFIG = JSON.stringify({
  packages: { '.': { 'extra-files': ['CMakeLists.txt', 'v.h'] }, lib: { 'extra-files': ['l.h'] } },
});
const tree = (engine: string, lib = '0.2.2', more: Record<string, string> = {}): VersionedTree => {
  const [major, minor, patch] = engine.split('.');
  const files: Record<string, string> = {
    'release-please-config.json': CONFIG,
    '.release-please-manifest.json': `{\n  ".": "${engine}",\n  "lib": "${lib}"\n}\n`,
    'CHANGELOG.md': `# Changes\n\n## ${engine}\n`,
    'CMakeLists.txt': `cmake_minimum_required(VERSION 3.24)\nproject(x\n    VERSION ${engine} # x-release-please-version\n)\n`,
    'v.h': [
      '// x-release-please-start-major',
      `#define MAJOR ${major}`,
      '// x-release-please-end',
      '// x-release-please-start-minor',
      `#define MINOR ${minor}`,
      '// x-release-please-end',
      `#define PATCH ${patch} // x-release-please-patch`,
      '#define LIMIT 4',
      '',
    ].join('\n'),
    'lib/l.h': `#define V "${lib}" /* x-release-please-version */\n`,
    ...more,
  };
  return (path) => files[path];
};
const ENGINE = ['.release-please-manifest.json', 'CHANGELOG.md', 'CMakeLists.txt', 'v.h'];

describe('a release-only change', () => {
  it('is the version bump release-please writes, for either product', () => {
    const engine = [...ENGINE, 'docs/changelog/0.5.0.md'];
    expect(notReleaseOnly(engine, tree('0.4.1'), tree('0.5.0'))).toBeUndefined();
    expect(
      notReleaseOnly(
        ['.release-please-manifest.json', 'lib/CHANGELOG.md', 'lib/l.h'],
        tree('0.4.1', '0.2.2', { 'lib/CHANGELOG.md': 'a' }),
        tree('0.4.1', '0.2.3', { 'lib/CHANGELOG.md': 'b' }),
      ),
    ).toBeUndefined();
  });

  const refused = (what: string, changed: string[], after: VersionedTree, why: RegExp) =>
    it(`is not ${what}`, () => {
      expect(notReleaseOnly(changed, tree('0.4.1'), after)).toMatch(why);
    });
  const bumped = tree('0.5.0');
  const edit =
    (path: string, from: string, to: string): VersionedTree =>
    (p) =>
      p === path ? bumped(p)?.replace(from, to) : bumped(p);

  refused(
    'the changelog of another version',
    [...ENGINE, 'docs/changelog/0.4.1.md'],
    bumped,
    /docs\/changelog\/0\.4\.1\.md/,
  );
  refused('any other file beside it', [...ENGINE, 'engine/a.cpp'], bumped, /engine\/a\.cpp/);
  refused(
    'a number changed on an unmarked line',
    ENGINE,
    edit('v.h', 'LIMIT 4', 'LIMIT 5'),
    /v\.h/,
  );
  refused(
    'the CMake minimum changed',
    ENGINE,
    edit('CMakeLists.txt', '3.24', '3.25'),
    /CMakeLists\.txt/,
  );
  refused(
    'code added to a marked line',
    ENGINE,
    edit('CMakeLists.txt', '0.5.0 #', '0.5.0 LANGUAGES C #'),
    /CMakeLists\.txt/,
  );
  refused(
    'a marked number that is not the released version',
    ENGINE,
    edit('CMakeLists.txt', '0.5.0', '9.9.9'),
    /CMakeLists\.txt/,
  );
  refused(
    'a marker added in the same change',
    ENGINE,
    edit('v.h', 'LIMIT 4', 'LIMIT 5 // x-release-please-minor'),
    /v\.h/,
  );
  refused('a version file bumped without the manifest', ['CMakeLists.txt'], bumped, /manifest/);
  refused('nothing at all', [], bumped, /no change/);
  refused('a file that is gone', ENGINE, (p) => (p === 'v.h' ? undefined : bumped(p)), /v\.h/);
  refused(
    'a config changed beside the bump',
    [...ENGINE, 'release-please-config.json'],
    bumped,
    /release-please-config\.json/,
  );
  refused(
    'a manifest that says anything but versions',
    ENGINE,
    (p) => (p === '.release-please-manifest.json' ? '{".": "0.5.0", "lib": "main"}' : bumped(p)),
    /manifest/,
  );
});

describe('against git', () => {
  const git = async (cwd: string, ...argv: string[]) => {
    const done = await run(['git', ...argv], cwd);
    if (done.code !== 0) throw new Error(`git ${argv.join(' ')}: ${done.stderr}`);
    return done.stdout.trim();
  };

  it('reads both sides of the diff, and refuses a base it cannot resolve or a mode change', async () => {
    using scratch = scratchDir('ulsp-release-only-');
    const { dir } = scratch;
    const write = async (files: VersionedTree) => {
      for (const path of [...ENGINE, 'release-please-config.json', 'lib/l.h'])
        await Bun.write(`${dir}/${path}`, files(path) ?? '');
    };
    const commit = async (subject: string) => {
      await git(dir, 'add', '-A');
      await git(
        dir,
        ...['-c', 'user.name=t', '-c', 'user.email=t@localhost', '-c', 'commit.gpgsign=false'],
        ...['commit', '-qm', subject],
      );
      return git(dir, 'rev-parse', 'HEAD');
    };
    await git(dir, 'init', '-q');
    await write(tree('0.4.1'));
    const base = await commit('base');
    await write(tree('0.5.0'));
    await Bun.write(`${dir}/docs/changelog/0.5.0.md`, '## 0.5.0\n');
    const release = await commit('release');
    expect(await releaseOnly(base, 'HEAD', dir)).toBe(true);
    for (const added of ['docs/changelog/0.4.9.md', 'docs/a.md', 'a.cpp']) {
      await Bun.write(`${dir}/${added}`, 'text\n');
      await commit(added);
      expect(await releaseOnly(base, 'HEAD', dir)).toBe(false);
      await git(dir, 'reset', '-q', '--hard', release);
    }
    expect(await releaseOnly('0'.repeat(40), 'HEAD', dir)).toBe(false);
    expect(await releaseOnly('HEAD', 'HEAD', dir)).toBe(false);
    chmodSync(`${dir}/v.h`, 0o755);
    await commit('mode');
    expect(await releaseOnly(base, 'HEAD', dir)).toBe(false);
    chmodSync(`${dir}/v.h`, 0o644);
    await Bun.write(`${dir}/new.cpp`, 'int x;\n');
    await commit('a source');
    expect(await releaseOnly(base, 'HEAD', dir)).toBe(false);
    expect(await releaseOnly(base, 'HEAD~2', dir)).toBe(true);
  });
});
