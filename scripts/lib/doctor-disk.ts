import { lstat, statfs } from 'node:fs/promises';
import { join, resolve } from 'node:path';
import { run } from './cmd.ts';
import type { Worktree } from './worktrees.ts';

const generated = ['build', 'graph-lite/build', 'node_modules', 'tmp/check'];

interface DiskPath {
  name: string;
  path: string;
}

interface DiskItem extends DiskPath {
  bytes: bigint;
}

interface Skipped {
  path: string;
  reason: string;
}

interface DiskWorktree {
  path: string;
  branch: string | null;
  locked: boolean;
  items: DiskItem[];
  bytes: bigint;
}

function missing(error: unknown): boolean {
  switch ((error as NodeJS.ErrnoException).code) {
    case 'ENOENT':
    case 'ENOTDIR':
      return true;
    default:
      return false;
  }
}

async function measure(
  item: DiskPath,
  skipped: Skipped[],
  beneath?: string,
): Promise<DiskItem | undefined> {
  try {
    // Check intermediate directories too: tmp/check could sit under a linked tmp.
    const parts = beneath === undefined ? [] : item.name.split('/');
    let current = beneath ?? item.path;
    for (const part of parts) {
      current = join(current, part);
      const stat = await lstat(current);
      if (stat.isSymbolicLink()) {
        skipped.push({ path: item.path, reason: 'directory is a symlink' });
        return undefined;
      }
    }
    const stat = await lstat(current);
    if (!stat.isDirectory()) {
      skipped.push({ path: item.path, reason: 'expected a real directory' });
      return undefined;
    }
    // The first field is the size. Parsing only it keeps even newlines in paths literal.
    const result = await run(['du', '-skx', item.path], undefined, { ...process.env, LC_ALL: 'C' });
    const kib = result.stdout.match(/^(\d+)\s/)?.[1];
    if (result.code !== 0 || kib === undefined) {
      skipped.push({ path: item.path, reason: result.stderr.trim() || 'du returned no size' });
      return undefined;
    }
    return { ...item, bytes: BigInt(kib) * 1024n };
  } catch (error) {
    if (!missing(error)) skipped.push({ path: item.path, reason: String(error) });
    return undefined;
  }
}

export async function diskInventory(
  root: string,
  worktrees: Worktree[],
  caches: DiskPath[] = [],
): Promise<{
  capacity: { available: bigint; total: bigint };
  worktrees: DiskWorktree[];
  caches: DiskItem[];
  skipped: Skipped[];
}> {
  const volume = await statfs(root, { bigint: true });
  const block = volume.frsize || volume.bsize;
  const skipped: Skipped[] = [];
  const work: DiskWorktree[] = [];
  let next = 0;
  async function scanWorktrees() {
    for (let tree = worktrees[next++]; tree; tree = worktrees[next++]) {
      const items: DiskItem[] = [];
      for (const name of generated) {
        const item = await measure({ name, path: resolve(tree.path, name) }, skipped, tree.path);
        if (item) items.push(item);
      }
      if (items.length === 0) continue;
      work.push({
        path: tree.path,
        branch: tree.branch,
        locked: tree.locked !== null,
        items,
        bytes: items.reduce((sum, item) => sum + item.bytes, 0n),
      });
    }
  }
  await Promise.all(Array.from({ length: Math.min(4, worktrees.length) }, scanWorktrees));
  work.sort((a, b) =>
    a.bytes === b.bytes ? a.path.localeCompare(b.path) : a.bytes > b.bytes ? -1 : 1,
  );
  const shared: DiskItem[] = [];
  for (const cache of caches) {
    const item = await measure({ ...cache, path: resolve(root, cache.path) }, skipped);
    if (item) shared.push(item);
  }
  return {
    capacity: { available: volume.bavail * block, total: volume.blocks * block },
    worktrees: work,
    caches: shared,
    skipped,
  };
}

export function formatDiskBytes(bytes: bigint): string {
  let value = Number(bytes);
  for (const unit of ['B', 'KiB', 'MiB', 'GiB', 'TiB']) {
    if (value < 1024 || unit === 'TiB') return `${value.toFixed(unit === 'B' ? 0 : 1)} ${unit}`;
    value /= 1024;
  }
  return `${bytes} B`;
}
