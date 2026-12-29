import { describe, expect, it } from 'bun:test';
import { existsSync, mkdirSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';
import { loadManifest } from './corpus-manifest.ts';
import { scipGitOverrides } from './lib/checkout.ts';
import { REPO_ROOT, Scratch } from './lib/paths.ts';
import {
  compileDatabase,
  expandTokens,
  installDownload,
  NPM_LOCK_DIR,
  prepareScipRepository,
  scopedSources,
} from './scip-indexer.ts';

it('initializes and commits a SCIP scratch repo with local Git settings isolated', async () => {
  const root = scratchDir('ulsp-scip-git-').dir;
  try {
    const repo = join(root, 'repo');
    mkdirSync(repo);
    const config = join(root, 'gitconfig');
    const globalIgnore = join(root, 'ignore');
    await Bun.write(globalIgnore, '*\n');
    await Bun.write(
      config,
      `[commit]\n  gpgSign = true\n[gpg]\n  program = missing-gpg\n[core]\n  excludesFile = ${globalIgnore}\n`,
    );
    await Bun.write(join(repo, '.gitignore'), 'ignored.py\n');
    await Bun.write(join(repo, 'ignored.py'), 'ignored');
    await Bun.write(join(repo, 'target.py'), 'def f(): pass\n');
    const env = { ...process.env, HOME: root, XDG_CONFIG_HOME: root, GIT_DIR: 'absent.git' };
    await Bun.write(join(root, '.gitconfig'), await Bun.file(config).text());
    expect(scipGitOverrides(env).GIT_DIR).toBeUndefined();
    await prepareScipRepository(repo, env);
    expect(
      (await run(['git', 'show', 'HEAD:target.py'], repo, { ...env, ...scipGitOverrides(env) }))
        .stdout,
    ).toBe('def f(): pass\n');
    expect(
      (await run(['git', 'ls-files'], repo, { ...env, ...scipGitOverrides(env) })).stdout,
    ).not.toContain('ignored.py');
  } finally {
    rmSync(root, { recursive: true, force: true });
  }
});

describe('installDownload', () => {
  const payload = new TextEncoder().encode('#!/bin/sh\necho pinned\n');
  const digest = (b: Uint8Array) => new Bun.CryptoHasher('sha256').update(b).digest('hex');
  const serve = (b: Uint8Array) => async (_url: string, to: string) => writeFileSync(to, b);

  it('refuses bytes that do not match the pin, installing nothing', async () => {
    using scratch = new Scratch('scip-digest');
    const d = { as: 'tool', url: 'https://example.invalid/tool', sha256: '0'.repeat(64) };
    await expect(installDownload(d, scratch.dir, serve(payload))).rejects.toThrow(/≠ pinned/);
    expect(existsSync(join(scratch.dir, 'tool'))).toBe(false);
  });

  it.each(['plain', 'gz', 'tar.gz'] as const)(
    'installs a %s download as an executable',
    async (kind) => {
      using scratch = new Scratch('scip-unpack');
      const src = join(scratch.dir, 'src');
      mkdirSync(src);
      writeFileSync(join(src, 'tool'), payload);
      writeFileSync(join(src, 'LICENSE'), 'not wanted');
      const body =
        kind === 'plain'
          ? payload
          : kind === 'gz'
            ? Bun.gzipSync(payload)
            : new Uint8Array(
                Bun.spawnSync(['tar', '-czf', '-', '-C', src, 'tool', 'LICENSE']).stdout,
              );
      const d = {
        as: 'tool',
        url: 'https://example.invalid/tool',
        sha256: digest(body),
        ...(kind === 'plain' ? {} : { unpack: kind }),
      };
      const dir = join(scratch.dir, 'tools');
      mkdirSync(dir);
      await installDownload(d, dir, serve(body));
      expect((await run([join(dir, 'tool')])).stdout).toBe('pinned\n');
      expect(existsSync(join(dir, 'LICENSE'))).toBe(false);
    },
  );
});

describe('what the indexer is given', () => {
  it('takes only the languages of the row inside its scope', () => {
    const files = ['src/a.ts', 'src/b.tsx', 'src/c.js', 'srcs/d.ts', 'e.ts', 'src/stub.pyi'];
    expect(scopedSources(files, 'src', ['typescript', 'tsx'])).toEqual(['src/a.ts', 'src/b.tsx']);
    expect(scopedSources(files, undefined, ['typescript'])).toEqual([
      'src/a.ts',
      'srcs/d.ts',
      'e.ts',
    ]);
    expect(scopedSources(files, 'src', ['python'])).toEqual(['src/stub.pyi']);
  });

  it('compiles each source once and no header', () => {
    expect(compileDatabase('/r', ['src/a.cc', 'include/a.h'], ['-Iinclude'])).toEqual([
      { directory: '/r', file: 'src/a.cc', arguments: ['c++', '-Iinclude', '-c', 'src/a.cc'] },
    ]);
  });

  it('replaces tokens anywhere in an argument and refuses an unknown one', () => {
    expect(expandTokens(['@{sources}', '-x:{out}'], { sources: '/s', out: '/o' })).toEqual([
      '@/s',
      '-x:/o',
    ]);
    expect(() => expandTokens(['{nope}'], {})).toThrow(/unknown token \{nope\}/);
  });
});

// `npm ci` installs what the lockfile says, so the version a row names must be it, and
// every package must carry an integrity hash.
it('locks every npm indexer the manifest names, transitive packages included', async () => {
  const read = (f: string) => JSON.parse(readFileSync(join(REPO_ROOT, NPM_LOCK_DIR, f), 'utf8'));
  const { dependencies } = read('package.json') as { dependencies: Record<string, string> };
  const npm = (await loadManifest()).repos.flatMap((r) =>
    r.scip && !r.scip.downloads ? [r.scip.indexer] : [],
  );
  expect(
    Object.entries(dependencies)
      .map(([name, version]) => `${name}@${version}`)
      .sort(),
  ).toEqual(npm.sort());
  const { packages } = read('package-lock.json') as {
    packages: Record<string, { integrity?: string; resolved?: string }>;
  };
  const unpinned = Object.entries(packages).filter(
    ([path, p]) => path && !(p.integrity && p.resolved?.startsWith('https://registry.npmjs.org/')),
  );
  expect(unpinned).toEqual([]);
});
