import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { HELD_ENV, lockTree } from './tree-lock.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

/** A process that takes the lock on `tree`, prints "held", and runs `then`. */
function holder(root: string, what: string, then: string) {
  const proc = Bun.spawn(
    [
      process.execPath,
      '-e',
      `import { lockTree } from ${JSON.stringify(`${import.meta.dir}/tree-lock.ts`)};
       import { attach } from ${JSON.stringify(`${import.meta.dir}/cmd.ts`)};
       using lock = await lockTree('dev', ${JSON.stringify(what)}, ${JSON.stringify(root)});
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

  it('stays locked while a build the killed holder started is still running', async () => {
    const first = holder(root, 'bin/dev build', "await attach(['sleep', '2'], '/', lock.fds);");
    expect(await text(first.out)).toBe('held\n');
    await Bun.sleep(300); // Let it start the sleep.
    first.proc.kill('SIGKILL');
    await first.proc.exited;
    const killed = Date.now();
    using lock = await lockTree('dev', 'x', root);
    expect(lock.fds).toHaveLength(1);
    expect(Date.now() - killed).toBeGreaterThan(1000);
  });

  it("counts only its own checkout: another one's build/dev is another tree", async () => {
    const other = mkdtempSync(join(tmpdir(), 'ulsp-lock-'));
    try {
      using mine = await lockTree('dev', 'x', root);
      using theirs = await lockTree('dev', 'x', other);
      expect([mine, theirs].map((lock) => lock.fds.length)).toEqual([1, 1]);
    } finally {
      rmSync(other, { recursive: true, force: true });
    }
  });

  it('does not wait for itself: what the holder starts knows the tree is held', async () => {
    {
      using outer = await lockTree('dev', 'bin/check', root);
      using inner = await lockTree('dev', 'bin/dev build', root);
      using other = await lockTree('asan', 'bin/dev asan', root);
      expect([outer, inner, other].map((lock) => lock.fds.length)).toEqual([1, 0, 1]);
      expect(process.env[HELD_ENV]).toBe(`${root}/tmp/locks/dev.lock\n${root}/tmp/locks/asan.lock`);
    }
    expect(process.env[HELD_ENV]).toBe('');
    using again = await lockTree('dev', 'x', root);
    expect(again.fds).toHaveLength(1);
  });
});
