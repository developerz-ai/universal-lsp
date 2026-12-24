import { describe, expect, it } from 'bun:test';
import { mkdtemp, rm } from 'node:fs/promises';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import {
  ALONE_RUNS,
  BUDGET_SECONDS,
  describeOverrun,
  EXEMPT,
  measureCommand,
  overBudget,
  overBudgetAlone,
  passed,
  registeredCommand,
  WALL_GUARD_SECONDS,
} from './test-budget.ts';

describe('test budget', () => {
  it('flags a test over budget, slowest first, and spares an exempt one', () => {
    const times = new Map([
      ['under', BUDGET_SECONDS - 0.01],
      ['over', BUDGET_SECONDS + 1],
      ['worst', BUDGET_SECONDS * 3],
      ['labelled', BUDGET_SECONDS * 9],
    ]);
    expect(overBudget(times, { labelled: 'its cost is the property' })).toEqual([
      { name: 'worst', seconds: BUDGET_SECONDS * 3 },
      { name: 'over', seconds: BUDGET_SECONDS + 1 },
    ]);
  });

  it('every exemption names its reason', () => {
    for (const [name, reason] of Object.entries(EXEMPT)) {
      expect(name).toMatch(/^\w+\.\S+$/);
      expect(reason.length).toBeGreaterThan(20);
    }
  });

  it('judges an overrun by its CPU time alone: blocked I/O is not a slow test', async () => {
    const times = new Map([
      ['io.T.blockedOnFsync', 10.06],
      ['cpu.T.burnsTheCore', 14],
      ['hang.T.wallOverTheGuard', 70],
      ['fast.F.fast', 0.2],
    ]);
    const measured: string[] = [];
    const alone: Record<string, { wall: number; cpu: number }> = {
      'io.T.blockedOnFsync': { wall: 12, cpu: 0.04 },
      'cpu.T.burnsTheCore': { wall: 12.6, cpu: 12.5 },
      'hang.T.wallOverTheGuard': { wall: WALL_GUARD_SECONDS + 5, cpu: 0.1 },
    };
    const over = await overBudgetAlone(times, async (name) => {
      measured.push(name);
      return alone[name] ?? { wall: 0, cpu: 0 };
    });
    // Only suite overruns are re-run; CPU decides, wall only past the hang guard. A CPU
    // overrun is measured ALONE_RUNS times: one that is over every time is the test's own.
    expect(measured.sort()).toEqual([
      ...Array<string>(ALONE_RUNS).fill('cpu.T.burnsTheCore'),
      'hang.T.wallOverTheGuard',
      'io.T.blockedOnFsync',
    ]);
    const ran = { stopped: false, load: expect.any(Number) };
    expect(over).toEqual([
      {
        name: 'hang.T.wallOverTheGuard',
        seconds: 70,
        wall: WALL_GUARD_SECONDS + 5,
        cpu: 0.1,
        ...ran,
      },
      { name: 'cpu.T.burnsTheCore', seconds: 14, wall: 12.6, cpu: 12.5, ...ran },
    ]);
  });

  it('judges a CPU overrun by its cheapest run alone: a neighbour inflates one sample, not all', async () => {
    const samples: Record<string, number[]> = {
      'noisy.T.oneBadSample': [BUDGET_SECONDS * 1.3, BUDGET_SECONDS * 0.6],
      'heavy.T.alwaysOver': [BUDGET_SECONDS * 1.5, BUDGET_SECONDS * 1.4, BUDGET_SECONDS * 1.6],
    };
    const runs: Record<string, number> = {};
    const over = await overBudgetAlone(
      new Map([
        ['noisy.T.oneBadSample', BUDGET_SECONDS * 2],
        ['heavy.T.alwaysOver', BUDGET_SECONDS * 2],
      ]),
      async (name) => {
        const i = runs[name] ?? 0;
        runs[name] = i + 1;
        const cpu = samples[name]?.[i] ?? Number.NaN;
        return { wall: cpu, cpu };
      },
    );
    // The noisy one stops at its first run within budget; the heavy one is over every time.
    expect(runs).toEqual({ 'noisy.T.oneBadSample': 2, 'heavy.T.alwaysOver': ALONE_RUNS });
    expect(over.map((o) => [o.name, o.cpu])).toEqual([
      ['heavy.T.alwaysOver', BUDGET_SECONDS * 1.4],
    ]);
  });

  it('still fails a test the hang guard stopped, and says what it used and what ran beside it', async () => {
    const child = [process.execPath, '-e', 'await Bun.sleep(60_000)'];
    const [over, ...rest] = await overBudgetAlone(new Map([['storm.T.p99', 61]]), () =>
      measureCommand(child, process.cwd(), 0.5),
    );
    expect(rest).toEqual([]);
    expect(over).toMatchObject({ name: 'storm.T.p99', stopped: true });
    expect(over?.wall).toBeGreaterThanOrEqual(0.5);
    const at = { name: 'storm.T.p99', seconds: 61, wall: 60.02, cpu: 3.1, stopped: true, load: 84 };
    expect(describeOverrun(at, 16)).toBe(
      'storm.T.p99: 3.1s CPU, 60.0s wall alone (stopped by the 60s hang guard), 61.0s in the ' +
        'suite, machine load 84 on 16 cores: within its CPU budget, so the load is the likely cause',
    );
    // On a quiet machine, or over in CPU, the test is to blame.
    expect(describeOverrun({ ...at, load: 2 }, 16)).toEndWith('machine load 2 on 16 cores');
    expect(describeOverrun({ ...at, cpu: 40 }, 16)).toEndWith('machine load 84 on 16 cores');
    // Any other failure to measure is not a verdict.
    const broken = overBudgetAlone(new Map([['a.A.t', 61]]), async () => {
      throw new Error('did not pass when re-run alone');
    });
    await expect(broken).rejects.toThrow('did not pass');
  });

  it('measures CPU time from a real process', async () => {
    const busy = await measureCommand(
      [process.execPath, '-e', 'while (process.cpuUsage().user < 50_000) {} console.log("0.7.0")'],
      process.cwd(),
      5,
    );
    expect(busy.code).toBe(0);
    expect(busy.stdout).toBe('0.7.0\n'); // what `passed` may judge it by
    expect(busy.cpu).toBeGreaterThanOrEqual(0.05);
  });

  it('kills an overdue child before it can finish', async () => {
    const scratch = await mkdtemp(join(tmpdir(), 'ulsp-test-deadline-'));
    try {
      const completed = join(scratch, 'completed');
      const child = [
        process.execPath,
        '-e',
        'await Bun.sleep(1000); await Bun.write(process.argv[1], "finished")',
        completed,
      ];
      // A second between the deadline and the child's finish: a loaded machine fires the
      // deadline late, never that late. Then past the finish, so a child left alive shows.
      await expect(measureCommand(child, scratch, 0.05)).rejects.toThrow(
        'exceeded the 0.05s wall deadline',
      );
      await Bun.sleep(1300);
      expect(await Bun.file(completed).exists()).toBe(false);
    } finally {
      await rm(scratch, { recursive: true, force: true });
    }
  });

  it('closes a grandchild’s connection when the rerun times out', async () => {
    const connected = Promise.withResolvers<void>();
    const closed = Promise.withResolvers<boolean>();
    const listener = Bun.listen({
      hostname: '127.0.0.1',
      port: 0,
      socket: {
        open: () => connected.resolve(),
        close: () => closed.resolve(true),
        data: () => {},
      },
    });
    const grandchild = `
      await Bun.connect({
        hostname: '127.0.0.1',
        port: ${listener.port},
        socket: { close: () => process.exit(0), data: () => {} },
      });
    `;
    const child = `
      await Bun.spawn([process.execPath, '-e', ${JSON.stringify(grandchild)}]).exited;
    `;
    try {
      const deadline = measureCommand([process.execPath, '-e', child], process.cwd(), 1.5).then(
        () => '',
        (error: Error) => error.message,
      );
      const started = await Promise.race([
        connected.promise.then(() => true),
        deadline.then(() => false),
      ]);
      expect(await deadline).toContain('exceeded the 1.5s wall deadline');
      expect(started).toBe(true);
      const timer = setTimeout(() => closed.resolve(false), 1000);
      try {
        expect(await closed.promise).toBe(true);
      } finally {
        clearTimeout(timer);
      }
    } finally {
      listener.stop(true);
    }
  });

  it('does not count a blocked child’s wall time as CPU time', async () => {
    const child = [process.execPath, '-e', 'await Bun.sleep(200)'];
    const measured = await measureCommand(child, process.cwd(), 5);
    expect(measured.code).toBe(0);
    expect(measured.wall - measured.cpu).toBeGreaterThan(0.1);
  });

  it('never re-measures an exempt test', async () => {
    const name = Object.keys(EXEMPT)[0] as string;
    const over = await overBudgetAlone(new Map([[name, BUDGET_SECONDS + 5]]), async () => {
      throw new Error('measured an exempt test');
    });
    expect(over).toEqual([]);
  });

  it("takes a re-run's command from what ctest registered, never from the log", () => {
    const showOnly = {
      tests: [
        {
          name: 'a.A.t',
          command: ['/b/x y\\z', '--gtest_filter=A.t'],
          properties: [
            { name: 'LABELS', value: ['unit'] },
            { name: 'WORKING_DIRECTORY', value: '/b/tests' },
          ],
        },
      ],
    };
    expect(registeredCommand(showOnly, 'a.A.t', '/copy', '/b')).toEqual({
      argv: ['/b/x y\\z', '--gtest_filter=A.t'],
      cwd: '/b/tests',
      passes: [],
    });
    expect(registeredCommand(showOnly, 'b.B.t', '/copy', '/b')).toBeUndefined();
  });

  it('runs a test without a directory of its own in the build, not in the copy', () => {
    const listed = (value: string) => ({
      tests: [{ name: 't', command: ['x'], properties: [{ name: 'WORKING_DIRECTORY', value }] }],
    });
    const cwd = (value: string) => registeredCommand(listed(value), 't', '/copy', '/b')?.cwd;
    expect(cwd('/copy')).toBe('/b');
    expect(cwd('/copy/tests/x')).toBe('/b/tests/x');
    expect(cwd('/copy-2/tests')).toBe('/copy-2/tests');
  });

  it('judges a run as ctest does: by its output where a test names one, else by its exit', () => {
    const command = (properties: Array<{ name: string; value: unknown }>) => {
      const at = { name: 'WORKING_DIRECTORY', value: '/b' };
      const tests = [{ name: 't', command: ['x'], properties: [at, ...properties] }];
      const found = registeredCommand({ tests }, 't', '/copy', '/b');
      if (found === undefined) throw new Error('not listed');
      return found;
    };
    const plain = command([]);
    expect(passed(plain, 0, '')).toBe(true);
    expect(passed(plain, 2, 'not a directory')).toBe(false);
    // engine_cli_smoke.utf8 is a refusal, exit 2, that must name the path as it was given.
    const refusal = command([
      { name: 'PASS_REGULAR_EXPRESSION', value: ["'[^?]*' is not a directory", '^fine\n$'] },
    ]);
    expect(passed(refusal, 2, "ulsp: '/b/\u4e2d' is not a directory\n")).toBe(true);
    expect(passed(refusal, 0, 'fine\n')).toBe(true);
    expect(passed(refusal, 0, "'/b/?' is not a directory")).toBe(false);
  });

  it('fails loudly on ctest output it cannot read', () => {
    expect(() => registeredCommand({}, 'a.A.t', '/copy', '/b')).toThrow('no `tests` array');
    expect(() => registeredCommand({ tests: [{ name: 'a.A.t' }] }, 'a.A.t', '/copy', '/b')).toThrow(
      'no command or WORKING_DIRECTORY',
    );
  });
});
