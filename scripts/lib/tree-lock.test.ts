import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  mkdirSync,
  mkdtempSync,
  readFileSync,
  renameSync,
  rmSync,
  symlinkSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { HELD_ENV, lockCheckout, lockTree } from './tree-lock.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

/**
 * A process that takes the lock on `tree`, prints "held", and runs `then`. `busy` is
 * the source of the function that words a wait, when not the default one.
 */
function holder(root: string, what: string, then: string, busy = 'undefined') {
  const proc = Bun.spawn(
    [
      process.execPath,
      '-e',
      `import { lockTree } from ${JSON.stringify(`${import.meta.dir}/tree-lock.ts`)};
       import { attach } from ${JSON.stringify(`${import.meta.dir}/cmd.ts`)};
       using lock = await lockTree('dev', ${JSON.stringify(what)}, ${JSON.stringify(root)}, ${busy});
       console.log('held'); ${then}`,
    ],
    { env: { ...process.env, [HELD_ENV]: '' }, stdout: 'pipe', stderr: 'pipe' },
  );
  return { proc, out: proc.stdout.getReader(), err: proc.stderr.getReader() };
}
const text = async (reader: ReadableStreamDefaultReader<Uint8Array>) =>
  new TextDecoder().decode((await reader.read()).value);

describe.skipIf(process.platform === 'win32')('lockTree', () => {
  let root: string;
  const inherited = process.env[HELD_ENV];
  beforeEach(() => {
    root = mkdtempSync(join(tmpdir(), 'ulsp-lock-'));
    delete process.env[HELD_ENV]; // bin/check runs these tests and may hold a tree itself.
  });
  afterEach(() => {
    rmSync(root, { recursive: true, force: true });
    if (inherited === undefined) delete process.env[HELD_ENV];
    else process.env[HELD_ENV] = inherited;
  });

  it('makes a second holder wait, naming the first, and gives way when that is SIGKILLed', async () => {
    const first = holder(root, 'bin/dev test Store', 'await Bun.sleep(60_000);');
    expect(await text(first.out)).toBe('held\n');
    const second = holder(root, 'bin/check', '');
    try {
      const said = await text(second.err);
      expect(said).toContain(
        `build/dev is in use by pid ${first.proc.pid} (bin/dev test Store), for `,
      );
      const taken = text(second.out);
      expect(await Promise.race([taken, Bun.sleep(400)])).toBeUndefined();
      first.proc.kill('SIGKILL');
      expect(await taken).toBe('held\n');
      expect(await second.proc.exited).toBe(0);
    } finally {
      first.proc.kill('SIGKILL');
      second.proc.kill('SIGKILL');
    }
  });

  it('words a wait as its caller names the resource', async () => {
    const first = holder(root, 'bin/pr reply 355', 'await Bun.sleep(60_000);');
    expect(await text(first.out)).toBe('held\n');
    const label = `(who) => "PR 355's replies are being posted by " + who`;
    const second = holder(root, 'bin/pr reply 355', '', label);
    try {
      expect(await text(second.err)).toContain(
        `PR 355's replies are being posted by pid ${first.proc.pid} (bin/pr reply 355), for `,
      );
    } finally {
      first.proc.kill('SIGKILL');
      second.proc.kill('SIGKILL');
    }
  });

  it('stays locked while a build the killed holder started is still running', async () => {
    const first = holder(root, 'bin/dev build', "await attach(['sleep', '2'], '/', lock.fds);");
    expect(await text(first.out)).toBe('held\n');
    await Bun.sleep(300); // Let it start the sleep.
    first.proc.kill('SIGKILL');
    await first.proc.exited;
    const killed = Date.now();
    using lock = await lockTree('dev', 'x', root);
    expect(lock.fds).toHaveLength(2);
    expect(Date.now() - killed).toBeGreaterThan(1000);
  });

  it("counts only its own checkout: another one's build/dev is another tree", async () => {
    const other = mkdtempSync(join(tmpdir(), 'ulsp-lock-'));
    try {
      using mine = await lockTree('dev', 'x', root);
      using theirs = await lockTree('dev', 'x', other);
      expect([mine, theirs].map((lock) => lock.fds.length)).toEqual([2, 2]);
    } finally {
      rmSync(other, { recursive: true, force: true });
    }
  });

  it('does not wait for itself: what the holder starts knows the tree is held', async () => {
    {
      using outer = await lockTree('dev', 'bin/check', root);
      using inner = await lockTree('dev', 'bin/dev build', root);
      using other = await lockTree('asan', 'bin/dev asan', root);
      expect([outer, inner, other].map((lock) => lock.fds.length)).toEqual([2, 0, 2]);
      expect(JSON.parse(process.env[HELD_ENV] ?? '')).toEqual([
        `${root}/tmp/locks/dev.lock`,
        `${root}/tmp/locks/asan.lock`,
      ]);
    }
    expect(process.env[HELD_ENV]).toBe('[]');
    using again = await lockTree('dev', 'x', root);
    expect(again.fds).toHaveLength(2);
  });

  it('does not wait for itself in a checkout whose path holds a line break', async () => {
    const odd = join(root, 'a\nb');
    mkdirSync(odd);
    using _outer = await lockTree('dev', 'x', odd);
    using inner = await lockTree('dev', 'x', odd);
    expect(inner.fds).toEqual([]);
  });

  it("never writes through a link, or over a file that is not a lock's", async () => {
    const outside = join(root, 'outside');
    mkdirSync(outside);
    writeFileSync(join(outside, 'dev.lock'), 'only copy');
    symlinkSync(outside, join(root, 'tmp'));
    await expect(lockTree('dev', 'x', root)).rejects.toThrow(/tmp is a link/);
    rmSync(join(root, 'tmp'));
    mkdirSync(join(root, 'tmp'));
    symlinkSync(outside, join(root, 'tmp/locks'));
    await expect(lockTree('dev', 'x', root)).rejects.toThrow(/tmp\/locks is a link/);
    rmSync(join(root, 'tmp/locks'));
    mkdirSync(join(root, 'tmp/locks'));
    symlinkSync(join(outside, 'dev.lock'), join(root, 'tmp/locks/dev.lock'));
    await expect(lockTree('dev', 'x', root)).rejects.toThrow(/dev\.lock is a link/);
    writeFileSync(join(root, 'tmp/locks/asan.lock'), 'my notes\non asan\n');
    await expect(lockTree('asan', 'x', root)).rejects.toThrow(/asan\.lock is no lock file/);
    expect(readFileSync(join(outside, 'dev.lock'), 'utf8')).toBe('only copy');
    expect(readFileSync(join(root, 'tmp/locks/asan.lock'), 'utf8')).toContain('my notes');
  });

  it('waits on a record its holder is just writing', async () => {
    using _held = await lockTree('dev', 'bin/dev build', root);
    writeFileSync(join(root, 'tmp/locks/dev.lock'), ''); // Truncated, not written yet.
    const second = holder(root, 'bin/check', '');
    try {
      expect(await text(second.err)).toContain('build/dev is in use by another process');
      writeFileSync(join(root, 'tmp/locks/dev.lock'), '12'); // Half of it.
      expect(await Promise.race([second.proc.exited, Bun.sleep(600)])).toBeUndefined();
    } finally {
      second.proc.kill('SIGKILL');
    }
  });

  it('keeps the lock of the checkout apart from that of any tree', async () => {
    for (const tree of ['checkout', '.checkout'])
      expect((await lockTree(tree, 'x', root)).fds).toHaveLength(2);
  });

  it('lockCheckout refuses while anything builds, and lets nothing start after', async () => {
    {
      using _build = await lockTree('dev', 'bin/dev build', root);
      expect(lockCheckout(root)).toMatch(
        /^build\/dev is in use by pid \d+ \(bin\/dev build\), for /,
      );
    }
    const removal = lockCheckout(root);
    if (typeof removal === 'string') throw new Error(removal);
    const first = holder(root, 'bin/dev build', '');
    expect(await text(first.err)).toContain('is being removed by bin/dev worktree rm');
    renameSync(root, `${root}-gone`);
    removal[Symbol.dispose]();
    expect(await text(first.err)).toContain('was removed while this waited');
    expect(await first.proc.exited).not.toBe(0);
    renameSync(`${root}-gone`, root);
  });
});
