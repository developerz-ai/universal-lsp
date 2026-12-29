import { describe, expect, it } from 'bun:test';
import { readdirSync } from 'node:fs';

import { REPO_ROOT } from '../lib/git.ts';
import {
  type Baseline,
  compare,
  failed,
  markdown,
  PerfGateError,
  pace,
  parseBaseline,
} from './gate.ts';

const baseline: Baseline = {
  corpus: 'ripgrep',
  box: 'test',
  metrics: {
    noop_sync_ms: { value: 100, tolerance: 0.1, better: 'lower' },
    cache_mb: { value: 10, tolerance: 0.05, better: 'lower' },
  },
};

describe('perf gate', () => {
  it('passes within tolerance', () => {
    const rows = compare(
      { corpus: 'ripgrep', metrics: { noop_sync_ms: 109, cache_mb: 10 } },
      baseline,
    );
    expect(rows.map((r) => r.verdict)).toEqual(['ok', 'ok']);
    expect(failed(rows)).toBe(false);
  });

  it('fails a regression past tolerance and names it', () => {
    const rows = compare(
      { corpus: 'ripgrep', metrics: { noop_sync_ms: 111, cache_mb: 10 } },
      baseline,
    );
    expect(rows[0]?.verdict).toBe('regressed');
    expect(failed(rows)).toBe(true);
    expect(markdown('ripgrep', rows)).toContain(
      '| noop_sync_ms | 100 | 111 | +11.0% | ±10% | regressed |',
    );
  });

  it('reports an improvement as a re-pin, not a failure', () => {
    const rows = compare(
      { corpus: 'ripgrep', metrics: { noop_sync_ms: 50, cache_mb: 10 } },
      baseline,
    );
    expect(rows[0]?.verdict).toBe('improved');
    expect(failed(rows)).toBe(false);
    expect(markdown('ripgrep', rows)).toContain('improved (re-pin)');
  });

  it('treats higher-is-better metrics the other way round', () => {
    const b: Baseline = {
      ...baseline,
      metrics: { rate: { value: 100, tolerance: 0.1, better: 'higher' } },
    };
    expect(compare({ corpus: 'ripgrep', metrics: { rate: 80 } }, b)[0]?.verdict).toBe('regressed');
    expect(compare({ corpus: 'ripgrep', metrics: { rate: 120 } }, b)[0]?.verdict).toBe('improved');
  });

  it('fails a metric the result does not report', () => {
    const rows = compare({ corpus: 'ripgrep', metrics: { noop_sync_ms: 100 } }, baseline);
    expect(rows[1]?.verdict).toBe('missing');
    expect(failed(rows)).toBe(true);
  });

  it('fails a time of 0: that is of a call nobody made', () => {
    const rows = compare(
      { corpus: 'ripgrep', metrics: { noop_sync_ms: 0, cache_mb: 0 } },
      baseline,
    );
    expect(rows.map((r) => r.verdict)).toEqual(['missing', 'improved']); // sizes do reach 0
    expect(failed(rows)).toBe(true);
  });

  it('fails a metric past its spec target even within tolerance', () => {
    const b: Baseline = {
      ...baseline,
      metrics: { cache_ratio: { value: 0.48, tolerance: 0.1, better: 'lower', target: 0.5 } },
    };
    const within = compare({ corpus: 'ripgrep', metrics: { cache_ratio: 0.5 } }, b);
    expect(within[0]?.verdict).toBe('ok');
    const past = compare({ corpus: 'ripgrep', metrics: { cache_ratio: 0.51 } }, b);
    expect(past[0]?.verdict).toBe('off target');
    expect(failed(past)).toBe(true);
    expect(markdown('ripgrep', past)).toContain(
      '| cache_ratio | 0.48 | 0.51 | +6.3% | ±10% | off target (≤ 0.5) |',
    );
  });

  it('rejects a baseline already off its own target', () => {
    expect(() =>
      parseBaseline(
        {
          corpus: 'x',
          box: 'y',
          metrics: { a: { value: 0.6, tolerance: 0.1, better: 'lower', target: 0.5 } },
        },
        'b.json',
      ),
    ).toThrow('target');
  });

  it('says how far all wall-clock rows are off, and a red row against that', () => {
    const names = ['a_ms', 'b_ms', 'c_ms', 'd_ms_per_mloc', 'e_ms'];
    const b: Baseline = {
      ...baseline,
      metrics: Object.fromEntries(
        [...names, 'cache_mb'].map((n) => [n, { value: 100, tolerance: 0.5, better: 'lower' }]),
      ),
    };
    const measured = {
      a_ms: 140,
      b_ms: 138,
      c_ms: 420,
      d_ms_per_mloc: 141,
      e_ms: 130,
      cache_mb: 1,
    };
    const rows = compare({ corpus: 'ripgrep', metrics: measured }, b);
    expect(pace(rows)).toContain('median of 5 wall-clock rows is +40% against the baseline');
    expect(pace(rows)).toContain('Red rows against that median: c_ms +200%.');
    expect(rows[2]?.verdict).toBe('regressed'); // said beside it, the verdict stays
    expect(rows.slice(0, 2).map((r) => r.verdict)).toEqual(['ok', 'ok']);
  });

  it('says nothing of the machine from a few rows', () => {
    const rows = compare(
      { corpus: 'ripgrep', metrics: { noop_sync_ms: 140, cache_mb: 10 } },
      baseline,
    );
    expect(pace(rows)).toBe('');
  });

  it('refuses a result for another corpus', () => {
    expect(() => compare({ corpus: 'django', metrics: {} }, baseline)).toThrow(PerfGateError);
  });

  it('rejects a malformed baseline at the seam', () => {
    expect(() =>
      parseBaseline(
        { corpus: 'x', box: 'y', metrics: { a: { value: 1, tolerance: 0, better: 'lower' } } },
        'b.json',
      ),
    ).toThrow('metric "a"');
    expect(() => parseBaseline({ corpus: 'x' }, 'b.json')).toThrow('needs "corpus"');
    expect(() => parseBaseline({ corpus: 'x', box: 'y', metrics: {} }, 'b.json')).toThrow(
      'pins nothing',
    );
  });

  it('every committed baseline parses', async () => {
    const dir = `${REPO_ROOT}/bench/baselines`;
    const files = readdirSync(dir).filter((f) => f.endsWith('.json'));
    expect(files.length).toBeGreaterThan(0);
    for (const f of files) {
      const b = parseBaseline(await Bun.file(`${dir}/${f}`).json(), f);
      expect(`${b.corpus}.json`).toBe(f);
    }
  });
});
