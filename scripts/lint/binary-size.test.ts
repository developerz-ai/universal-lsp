import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { ADR, capFrom, checkSize, run } from './binary-size.ts';

describe('binary-size', () => {
  it('reads the cap from the real ADR 0011 (100 MB)', async () => {
    expect(await run()).toEqual([]);
    const text = await Bun.file(`${import.meta.dir}/../../${ADR}`).text();
    expect(capFrom(text)).toBe(100_000_000);
  });

  it('flags a binary over the cap and names both sizes', () => {
    const findings = checkSize('out/ulsp', 120_500_000, 100_000_000);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('120.5 MB, cap 100 MB');
  });

  it('passes a binary at the cap', () => {
    expect(checkSize('out/ulsp', 100_000_000, 100_000_000)).toEqual([]);
  });

  it('fails when the ADR stops stating a readable cap', async () => {
    const fx = await fixture({ [ADR]: '# ADR 0011\n\nNo cap here.\n' });
    const findings = await run(fx.root);
    expect(findings[0]?.message).toContain('no binary-size cap');
    fx.dispose();
  });

  it('checks a given binary against the cap, and a missing one fails', async () => {
    const fx = await fixture({
      [ADR]: 'a release-lane guard caps it (start 1 MB, ratchet down only)',
      'small.bin': 'x'.repeat(10),
      'big.bin': 'x'.repeat(1_000_001),
    });
    expect(await run(fx.root, `${fx.root}/small.bin`)).toEqual([]);
    expect((await run(fx.root, `${fx.root}/big.bin`))[0]?.message).toContain('cap 1 MB');
    expect((await run(fx.root, `${fx.root}/absent.bin`))[0]?.message).toContain('no such binary');
    fx.dispose();
  });
});
