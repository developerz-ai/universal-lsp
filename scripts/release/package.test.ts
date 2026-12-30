import { afterAll, describe, expect, it } from 'bun:test';
import { mkdirSync, readFileSync, rmSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { loadManifest } from '../vendor/manifest.ts';
import { packageTarget } from './package.ts';
import { THREAD_STACK, threadStack } from './thread-stack.ts';

const work = scratchDir('ulsp-package-').dir;
afterAll(() => rmSync(work, { recursive: true, force: true }));

const binary = join(work, 'ulsp');
const debug = join(work, 'ulsp.debug');
/** An ELF file of a header and one PT_GNU_STACK, whose threads get `stack` bytes. */
function elf(stack: number): Buffer {
  const file = Buffer.alloc(64 + 56);
  file.write('\x7fELF\x02\x01', 'latin1');
  file.writeBigUInt64LE(64n, 0x20);
  file.writeUInt16LE(56, 0x36);
  file.writeUInt16LE(1, 0x38);
  file.writeUInt32LE(0x6474e551, 64);
  file.writeBigUInt64LE(BigInt(stack), 64 + 0x28);
  return file;
}
writeFileSync(binary, elf(THREAD_STACK));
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
    const installed = join(unpacked, 'bin', 'ulsp');
    expect(readFileSync(installed)).toEqual(elf(THREAD_STACK));
    expect(statSync(installed).mode & 0o100).toBe(0o100); // the rest is the umask's
  });

  // The daemon of 1.5.2 had 128 KiB a thread, where its own limits leave room for 256 KiB.
  it('refuses a Linux binary whose threads get the little stack that musl gives by itself', async () => {
    const out = join(work, 'dist-stack');
    const small = join(work, 'small');
    for (const bytes of [elf(0), elf(THREAD_STACK - 1)]) {
      writeFileSync(small, bytes);
      await expect(
        packageTarget({ target: 'linux-arm64', binary: small, debug, licenses, out }),
      ).rejects.toThrow(/bytes of stack.*ReleaseStatic\.cmake/);
    }
    expect(threadStack(elf(4096))).toBe(4096);
    expect(() => threadStack(Buffer.from('#!/bin/sh\n'))).toThrow(/no 64-bit little-endian ELF/);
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
