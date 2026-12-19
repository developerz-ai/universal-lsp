import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run, unawaited } from './awaited-rejects.ts';

/** Spelled apart, so the fixtures below do not trip the guard they test. */
const E = 'expect';

describe('awaited-rejects', () => {
  it('flags a .rejects or .resolves assertion that nothing awaits, with its line', () => {
    const text = [
      `${E}(load()).rejects.toThrow('x');`,
      `  ${E}(f(a, b)).resolves.toBe(1);`,
      `${E}(`,
      '  load(),',
      ").rejects.toThrow('y');",
    ].join('\n');
    expect(unawaited(text)).toEqual([1, 2, 3]);
  });

  it('passes an awaited or returned assertion', () => {
    const text = [
      `await ${E}(load()).rejects.toThrow('x');`,
      `await ${E}(`,
      '  load(),',
      ").rejects.toThrow('y');",
      `return ${E}(load()).resolves.toBe(1);`,
      `${E}(sync()).toThrow();`,
    ].join('\n');
    expect(unawaited(text)).toEqual([]);
  });

  it('scans every test file under scripts/ and bench/', async () => {
    const fx = await fixture({
      'scripts/lib/a.test.ts': `${E}(p).rejects.toThrow('x');\n`,
      'bench/b.test.ts': `\n  ${E}(p).resolves.toBe(1);\n`,
      'scripts/lib/c.ts': `${E}(p).rejects.toThrow('not a test file');\n`,
    });
    try {
      const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
      expect(where).toEqual(['bench/b.test.ts:2', 'scripts/lib/a.test.ts:1']);
    } finally {
      fx.dispose();
    }
  });
});
