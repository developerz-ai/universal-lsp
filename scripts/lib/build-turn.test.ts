import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { existsSync, mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { lockBuild, mainCheckout, pressureOf, takeTurn } from './build-turn.ts';
import { scratchDir } from './scratch.ts';
import { HELD_ENV, lockCheckout } from './tree-lock.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

/** A process that takes `take`, prints "held", and runs `then`. */
function holder(root: string, take: string, then: string) {
  const proc = Bun.spawn(
    [
      process.execPath,
      '-e',
      `import { lockBuild, takeTurn } from ${JSON.stringify(`${import.meta.dir}/build-turn.ts`)};
       import { lockTree } from ${JSON.stringify(`${import.meta.dir}/tree-lock.ts`)};
       import { attach } from ${JSON.stringify(`${import.meta.dir}/cmd.ts`)};
       const root = ${JSON.stringify(root)};
       using lock = await ${take}; console.log('held'); ${then}`,
    ],
    { env: { ...process.env, [HELD_ENV]: '' }, stdout: 'pipe', stderr: 'pipe' },
  );
  return { proc, out: proc.stdout.getReader(), err: proc.stderr.getReader() };
}
const text = async (reader: ReadableStreamDefaultReader<Uint8Array>) =>
  new TextDecoder().decode((await reader.read()).value);

const REMOTE = "bin/dev remote 'bin/dev test Store'";
const BUILD = `lockBuild('dev', 'bin/dev test', ${JSON.stringify(REMOTE)}, root)`;

describe.skipIf(process.platform === 'win32')('one build at a time over all worktrees', () => {
  let main: string;
  let one: string;
  let two: string;
  let scratch: ReturnType<typeof scratchDir>;
  const inherited = process.env[HELD_ENV];
  beforeEach(() => {
    scratch = scratchDir('ulsp-turn-');
    main = scratch.dir;
    delete process.env[HELD_ENV]; // bin/check runs these tests and may hold a tree itself.
    mkdirSync(join(main, '.git/worktrees/one'), { recursive: true });
    [one, two] = ['one', 'two'].map((name) => {
      const at = join(main, '.claude/worktrees', name);
      mkdirSync(at, { recursive: true });
      writeFileSync(join(at, '.git'), `gitdir: ${main}/.git/worktrees/${name}\n`);
      return at;
    }) as [string, string];
  });
  afterEach(() => {
    scratch[Symbol.dispose]();
    if (inherited === undefined) delete process.env[HELD_ENV];
    else process.env[HELD_ENV] = inherited;
  });

  it('makes a build in a second worktree wait, and says who builds and where else it can go', async () => {
    const first = holder(one, BUILD, 'await Bun.sleep(60_000);');
    expect(await text(first.out)).toBe('held\n');
    const second = holder(two, BUILD, '');
    const third = holder(main, BUILD, '');
    try {
      for (const waiter of [second, third]) {
        const said = await text(waiter.err);
        expect(said).toContain(`pid ${first.proc.pid} (bin/dev test in one), for `);
        expect(said).toContain('Waiting; Ctrl-C to stop');
        expect(said).toContain(REMOTE);
      }
      const taken = [text(second.out), text(third.out)];
      expect(await Promise.race([...taken, Bun.sleep(400)])).toBeUndefined();
      first.proc.kill('SIGKILL');
      expect(await Promise.all(taken)).toEqual(['held\n', 'held\n']);
    } finally {
      for (const { proc } of [first, second, third]) proc.kill('SIGKILL');
    }
  });

  it('is kept by a ninja that outlives its killed bin/dev', async () => {
    const first = holder(one, BUILD, "await attach(['sleep', '2'], '/', lock.fds);");
    expect(await text(first.out)).toBe('held\n');
    await Bun.sleep(300); // Let it start the sleep.
    first.proc.kill('SIGKILL');
    await first.proc.exited;
    const killed = Date.now();
    using _lock = await lockBuild('dev', 'x', REMOTE, two);
    expect(Date.now() - killed).toBeGreaterThan(1000);
  });

  it('waits for its tree with empty hands: a program that runs from it stops no other build', async () => {
    const program = holder(one, "lockTree('dev', 'bin/dev run', root)", 'await Bun.sleep(60_000);');
    expect(await text(program.out)).toBe('held\n');
    const waiter = holder(one, BUILD, '');
    try {
      expect(await text(waiter.err)).toContain('build/dev is in use by pid');
      using other = await lockBuild('dev', 'x', REMOTE, two);
      expect(other.fds).toHaveLength(3);
    } finally {
      program.proc.kill('SIGKILL');
      waiter.proc.kill('SIGKILL');
    }
  });

  it('does not wait for itself: what the holder starts knows that it is its turn', async () => {
    {
      using outer = await lockBuild('dev', 'bin/check', REMOTE, one);
      using inner = await lockBuild('dev', 'bin/dev test', REMOTE, one);
      expect([outer, inner].map((lock) => lock.fds.length)).toEqual([3, 0]);
      expect(JSON.parse(process.env[HELD_ENV] ?? '')).toEqual([
        `${one}/tmp/locks/dev.lock`,
        `${main}/tmp/locks/turn`,
      ]);
      // It would wait for that tree with the turn in its hand, and everybody for it.
      await expect(lockBuild('asan', 'x', REMOTE, one)).rejects.toThrow(/build\/asan .*turn/);
    }
    expect(process.env[HELD_ENV]).toBe('[]');
    using again = await takeTurn('x', REMOTE, two);
    expect(again.fds).toHaveLength(1);
  });

  it('keeps no checkout from its removal but the one it builds in', async () => {
    using _build = await lockBuild('dev', 'bin/dev build', REMOTE, one);
    expect(lockCheckout(one)).toContain('build/dev is in use by');
    mkdirSync(join(two, 'tmp/locks'), { recursive: true });
    const removal = lockCheckout(two);
    if (typeof removal === 'string') throw new Error(removal);
    removal[Symbol.dispose]();
  });

  it('finds the main checkout, or takes its own where there is none', () => {
    expect(mainCheckout(one)).toBe(main);
    expect(mainCheckout(main)).toBe(main);
    writeFileSync(join(two, '.git'), 'gitdir: ../../../.git/worktrees/two\n'); // worktree.useRelativePaths
    expect(mainCheckout(two)).toBe(main);
    writeFileSync(join(two, '.git'), `gitdir: ${main}/.git/modules/two\n`); // a submodule
    expect(mainCheckout(two)).toBe(two);
    expect(existsSync(join(two, 'tmp'))).toBe(false);
  });
});

describe('pressureOf', () => {
  it('reads how long something waited for a CPU, and nothing where the kernel does not say', () => {
    const psi =
      'some avg10=79.05 avg60=82.15 avg300=81.12 total=1\nfull avg10=0.00 avg60=0.00 avg300=0.00 total=0\n';
    expect(pressureOf(psi)).toBe(79);
    expect(pressureOf('')).toBe(0);
    expect(pressureOf(null)).toBe(0);
  });
});
