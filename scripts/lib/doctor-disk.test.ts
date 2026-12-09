import { describe, expect, it } from 'bun:test';
import { mkdir, mkdtemp, rm, symlink, writeFile } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';
import { diskInventory } from './doctor-disk.ts';

describe('doctor disk inventory', () => {
  it.skipIf(process.platform === 'win32')(
    'ranks generated directories and preserves user files and symlink targets',
    async () => {
      const scratch = await mkdtemp(join(tmpdir(), 'ulsp-disk-'));
      try {
        const first = join(scratch, 'active checkout');
        const second = join(scratch, 'other\ncheckout');
        await mkdir(join(first, 'build'), { recursive: true });
        await mkdir(join(first, 'tmp/check'), { recursive: true });
        await mkdir(join(second, 'build'), { recursive: true });
        const notes = join(second, 'notes.txt');
        const external = join(scratch, 'elsewhere');
        await mkdir(external);
        await writeFile(join(external, 'data'), Buffer.alloc(32 * 1024));
        await writeFile(notes, 'only copy');
        await writeFile(join(first, 'build', 'artifact'), Buffer.alloc(64 * 1024));
        await writeFile(join(second, 'build', 'artifact'), Buffer.alloc(8 * 1024));
        await writeFile(join(first, 'tmp/check', 'test.log'), 'run log');
        await symlink(external, join(second, 'node_modules'), 'dir');

        const report = await diskInventory(first, [
          { path: first, head: 'a', branch: 'main', locked: null },
          { path: second, head: 'b', branch: null, locked: 'active worker' },
        ]);

        expect(report.capacity.available).toBeLessThanOrEqual(report.capacity.total);
        expect(report.worktrees.map(({ path }) => path)).toEqual([first, second]);
        expect(report.worktrees[0]?.items.map(({ name }) => name)).toEqual(['build', 'tmp/check']);
        expect(report.worktrees[1]?.items.map(({ name }) => name)).toEqual(['build']);
        expect(report.worktrees[1]?.locked).toBeTrue();
        expect(report.skipped.map(({ path }) => path)).toContain(join(second, 'node_modules'));
        expect(await Bun.file(notes).text()).toBe('only copy');
        expect(await Bun.file(join(external, 'data')).exists()).toBeTrue();
      } finally {
        await rm(scratch, { recursive: true, force: true });
      }
    },
  );
});
