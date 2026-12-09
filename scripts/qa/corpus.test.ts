import { expect, test } from 'bun:test';
import { mkdirSync, readdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { fetchOne } from './corpus.ts';
import { type CorpusRepo, fetchedDir } from './corpus-manifest.ts';
import { Scratch } from './lib/paths.ts';

test('concurrent corpus fetches publish one complete checkout', async () => {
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
  expect(readdirSync(cache)).toEqual([`fixture@${row.commit?.slice(0, 12)}`]);
  const checkout = fetchedDir(cache, row);
  expect(readFileSync(join(checkout, '.complete'), 'utf8')).toBe(`${row.commit}\n`);
  expect(readFileSync(join(checkout, 'hello.ts'), 'utf8')).toBe('export const hello = true;\n');
});
