import { expect, test } from 'bun:test';
import { existsSync, mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { activeCheckout, fetchOne } from './corpus.ts';
import { type CorpusRepo, fetchedDir } from './corpus-manifest.ts';
import { Scratch } from './lib/paths.ts';

test.each([false, true])(
  'concurrent fetches publish one complete checkout (incomplete %s)',
  async (incomplete) => {
    using scratch = new Scratch('concurrent-fetch');
    const original = join(scratch.dir, 'source');
    const cache = join(scratch.dir, 'corpus');
    mkdirSync(original);
    mkdirSync(cache);
    writeFileSync(join(original, 'hello.ts'), 'export const hello = true;\n');
    const archive = Bun.spawnSync(['tar', '-czf', '-', '-C', scratch.dir, 'source']);
    expect(archive.exitCode).toBe(0);
    const row: CorpusRepo = {
      name: 'fixture',
      url: 'https://github.com/example/fixture',
      tag: 'v1',
      commit: '1'.repeat(40),
      sha256: new Bun.CryptoHasher('sha256').update(archive.stdout).digest('hex'),
      languages: ['typescript'],
    };

    const checkout = fetchedDir(cache, row);
    if (incomplete) {
      mkdirSync(checkout);
      writeFileSync(join(checkout, 'stale.ts'), 'stale');
    }

    const downloads = new Set<string>();
    const bothStarted = Promise.withResolvers<void>();
    const download = async (_url: string, path: string): Promise<void> => {
      writeFileSync(path, archive.stdout);
      if (downloads.size !== 0) bothStarted.resolve();
      downloads.add(path);
      await bothStarted.promise;
    };

    const runs = await Promise.allSettled([
      fetchOne({ ...row }, cache, false, download),
      fetchOne({ ...row }, cache, false, download),
    ]);
    expect(downloads.size).toBe(2);
    expect(runs.map((run) => run.status)).toEqual(['fulfilled', 'fulfilled']);
    const ready = activeCheckout(checkout);
    expect(
      readdirSync(join(cache, '.publish')).filter((name) => name.startsWith('gen-')),
    ).toHaveLength(1);
    expect(readdirSync(ready).sort()).toEqual(['.complete', 'hello.ts']);
    expect(readFileSync(join(ready, '.complete'), 'utf8')).toBe(`${row.commit}\n`);
    expect(readFileSync(join(ready, 'hello.ts'), 'utf8')).toBe('export const hello = true;\n');
  },
);

test('an explicit repin refreshes an edited cache even when the commit is unchanged', async () => {
  using scratch = new Scratch('same-commit-repin');
  const source = join(scratch.dir, 'source');
  const cache = join(scratch.dir, 'corpus');
  mkdirSync(source);
  mkdirSync(cache);
  writeFileSync(join(source, 'hello.ts'), 'export const hello = true;\n');
  const git = (...args: string[]) => {
    const result = Bun.spawnSync(['git', '-C', source, ...args]);
    expect(result.exitCode).toBe(0);
    return result.stdout.toString().trim();
  };
  git('init', '-q');
  git('add', '-f', 'hello.ts');
  git(
    '-c',
    'user.name=QA',
    '-c',
    'user.email=qa@example.com',
    '-c',
    'commit.gpgSign=false',
    '-c',
    `core.hooksPath=${join(scratch.dir, 'no-hooks')}`,
    'commit',
    '-qm',
    'fixture',
  );
  git('-c', 'tag.gpgSign=false', 'tag', 'v1');
  const commit = git('rev-parse', 'HEAD');
  const archive = Bun.spawnSync([
    'git',
    '-C',
    source,
    'archive',
    '--format=tar.gz',
    '--prefix=source/',
    commit,
  ]);
  expect(archive.exitCode).toBe(0);
  const row: CorpusRepo = {
    name: 'fixture',
    url: source,
    tag: 'v1',
    commit,
    languages: ['typescript'],
  };
  const checkout = fetchedDir(cache, row);
  mkdirSync(checkout);
  writeFileSync(join(checkout, 'hello.ts'), 'an edited cache file\n');
  writeFileSync(join(checkout, '.complete'), `${commit}\n`);

  const previous = activeCheckout(checkout);
  await fetchOne(row, cache, true, async (_url, path) => {
    expect(activeCheckout(checkout)).toBe(previous);
    expect(readFileSync(join(previous, '.complete'), 'utf8')).toBe(`${commit}\n`);
    writeFileSync(path, archive.stdout);
  });
  expect(readFileSync(join(previous, 'hello.ts'), 'utf8')).toBe('an edited cache file\n');
  expect(readFileSync(join(previous, '.complete'), 'utf8')).toBe(`${commit}\n`);
  const ready = activeCheckout(checkout);
  expect(ready).not.toBe(previous);
  expect(readFileSync(join(ready, 'hello.ts'), 'utf8')).toBe('export const hello = true;\n');
  expect(readFileSync(join(ready, '.complete'), 'utf8')).toBe(`${commit}\n`);

  // A reader resolved the first generation before a second same-pin refresh.
  writeFileSync(join(ready, 'hello.ts'), 'another edited generation\n');
  await fetchOne(row, cache, true, async (_url, path) => {
    expect(activeCheckout(checkout)).toBe(ready);
    writeFileSync(path, archive.stdout);
  });
  const latest = activeCheckout(checkout);
  expect(latest).not.toBe(ready);
  expect(readFileSync(join(ready, 'hello.ts'), 'utf8')).toBe('another edited generation\n');
  expect(readFileSync(join(latest, 'hello.ts'), 'utf8')).toBe('export const hello = true;\n');

  const priorPin = { commit: row.commit, sha256: row.sha256 };
  writeFileSync(join(source, '.complete'), 'ordinary preexisting marker\n');
  const badArchive = Bun.spawnSync([
    'tar',
    '--exclude=.git',
    '-czf',
    '-',
    '-C',
    scratch.dir,
    'source',
  ]);
  expect(badArchive.exitCode).toBe(0);
  await expect(
    fetchOne(row, cache, true, async (_url, path) => {
      writeFileSync(path, badArchive.stdout);
    }),
  ).rejects.toThrow(/\.complete/);
  expect({ commit: row.commit, sha256: row.sha256 }).toEqual(priorPin);
  expect(activeCheckout(checkout)).toBe(latest);
});

test('rejects a completion marker supplied by an extracted archive', async () => {
  using scratch = new Scratch('reserved-completion-marker');
  const original = join(scratch.dir, 'source');
  const cache = join(scratch.dir, 'corpus');
  mkdirSync(original);
  mkdirSync(cache);
  writeFileSync(join(original, '.complete'), 'ordinary preexisting marker\n');
  const archive = Bun.spawnSync(['tar', '-czf', '-', '-C', scratch.dir, 'source']);
  expect(archive.exitCode).toBe(0);
  const row: CorpusRepo = {
    name: 'fixture',
    url: 'https://github.com/example/fixture',
    tag: 'v1',
    commit: '1'.repeat(40),
    sha256: new Bun.CryptoHasher('sha256').update(archive.stdout).digest('hex'),
    languages: ['typescript'],
  };

  await expect(
    fetchOne(row, cache, false, async (_url, path) => {
      writeFileSync(path, archive.stdout);
    }),
  ).rejects.toThrow(/\.complete/);
  expect(existsSync(activeCheckout(fetchedDir(cache, row)))).toBe(false);
});
