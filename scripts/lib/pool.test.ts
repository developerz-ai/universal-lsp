import { describe, expect, it } from 'bun:test';

import { PoolJobsError, runPool } from './pool.ts';

describe('runPool', () => {
  it('returns one result per item, in input order', async () => {
    // The first item finishes last: order must come from the input, not the clock.
    const out = await runPool([3, 1, 2], 3, async (n) => {
      for (let tick = 0; tick < n; tick += 1) await Promise.resolve();
      return n * 10;
    });
    expect(out).toEqual([30, 10, 20]);
  });

  it('never runs more than `jobs` workers at once, and does use them all', async () => {
    let live = 0;
    let peak = 0;
    let ran = 0;
    await runPool([...Array(10).keys()], 3, async () => {
      live += 1;
      peak = Math.max(peak, live);
      await Promise.resolve();
      live -= 1;
      ran += 1;
    });
    expect(peak).toBe(3);
    expect(ran).toBe(10);
  });

  it('handles an empty list', async () => {
    expect(await runPool([], 4, async () => 1)).toEqual([]);
  });

  it.each([0, -1, 1.5, Number.NaN])('rejects a job count of %p', (jobs) => {
    expect(() => runPool([1], jobs, async () => 1)).toThrow(PoolJobsError);
  });

  it('propagates a worker failure', async () => {
    const boom = runPool([1, 2], 2, async (n) => {
      if (n === 2) throw new Error('worker 2');
      return n;
    });
    await expect(boom).rejects.toThrow('worker 2');
  });
});
