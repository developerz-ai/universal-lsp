import { afterAll, describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { loadManifest } from '../vendor/manifest.ts';
import { packageTarget } from './package.ts';

const work = mkdtempSync(join(tmpdir(), 'ulsp-package-'));
afterAll(() => rmSync(work, { recursive: true, force: true }));

const binary = join(work, 'ulsp');
const debug = join(work, 'ulsp.debug');
writeFileSync(binary, '#!/bin/sh\necho 0.0.0\n');
writeFileSync(debug, 'symbols');
// What CMake writes into the build tree: one notice per manifest row.
const licenses = join(work, 'licenses');
mkdirSync(licenses);
const { dependencies } = await loadManifest(REPO_ROOT);
for (const dep of dependencies) writeFileSync(join(licenses, `${dep.name}.txt`), `${dep.spdx}\n`);

async function listing(archive: string): Promise<string[]> {
  const res = await run(['tar', '-tzf', archive]);
  expect(res.code).toBe(0);
  return res.stdout.split('\n').filter(Boolean);
}

describe('release packaging', () => {
  it('puts bin/ulsp one directory deep, so --strip-components=1 yields bin/ulsp', async () => {
    const out = join(work, 'dist');
    const [archive, debugArchive] = await packageTarget({
      target: 'linux-x64',
      binary,
      debug,
      licenses,
      out,
    });
    expect(archive).toBe(join(out, 'ulsp-linux-x64.tar.gz'));
    const entries = await listing(archive as string);
    expect(entries).toContain('ulsp-linux-x64/bin/ulsp');
    expect(entries).toContain('ulsp-linux-x64/LICENSE');
    expect(entries).toContain('ulsp-linux-x64/licenses/tree-sitter.txt');
    expect(entries.every((entry) => entry.startsWith('ulsp-linux-x64/'))).toBe(true);
    expect(await listing(debugArchive as string)).toContain('ulsp-linux-x64-debug/ulsp.debug');

    const unpacked = join(work, 'unpacked');
    mkdirSync(unpacked);
    const untar = await run(['tar', '-xzf', archive as string, '--strip-components=1'], unpacked);
    expect(untar.code).toBe(0);
    const ran = await run([join(unpacked, 'bin', 'ulsp')]);
    expect(ran).toMatchObject({ code: 0, stdout: '0.0.0\n' });
  });

  it('names the Windows executable ulsp.exe', async () => {
    const [archive] = await packageTarget({
      target: 'windows-x64',
      binary,
      debug,
      licenses,
      out: join(work, 'dist-windows'),
    });
    expect(await listing(archive as string)).toContain('ulsp-windows-x64/bin/ulsp.exe');
  });

  it('refuses to write a tarball without a binary, without symbols, or for an unknown target', async () => {
    const out = join(work, 'dist-bad');
    const empty = join(work, 'empty');
    writeFileSync(empty, '');
    const base = { target: 'linux-x64', binary, debug, licenses, out };
    await expect(packageTarget({ ...base, binary: join(work, 'absent') })).rejects.toThrow(
      /no binary/,
    );
    await expect(packageTarget({ ...base, binary: empty })).rejects.toThrow(/is empty/);
    await expect(packageTarget({ ...base, binary: work })).rejects.toThrow(/no binary/);
    await expect(packageTarget({ ...base, debug: join(work, 'absent') })).rejects.toThrow(
      /no debug symbols/,
    );
    await expect(packageTarget({ ...base, target: 'linux-riscv64' })).rejects.toThrow(
      /unknown target/,
    );
  });

  it('refuses to ship a binary without a license notice for every dependency', async () => {
    const partial = join(work, 'licenses-partial');
    mkdirSync(partial);
    writeFileSync(join(partial, 'tree-sitter.txt'), 'MIT\n');
    writeFileSync(join(partial, 'xxhash.txt'), '');
    await expect(
      packageTarget({ target: 'linux-x64', binary, debug, licenses: partial, out: work }),
    ).rejects.toThrow(/no license notice for 'xxhash'/);
  });
});
