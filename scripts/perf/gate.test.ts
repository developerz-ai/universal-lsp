import { describe, expect, it } from 'bun:test';
import { readdirSync } from 'node:fs';

import { REPO_ROOT } from '../lib/git.ts';
import {
  type Baseline,
  compare,
  failed,
  markdown,
  PerfGateError,
  parseBaseline,
  type Result,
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

const load = async (name: string) => {
  const raw = await Bun.file(`${REPO_ROOT}/bench/baselines/${name}.json`).json();
  return parseBaseline(raw, `${name}.json`);
};

describe('baseline targets belong to the corpora docs assign them to', () => {
  it('django keeps tolerances but not the ripgrep-only hard targets', async () => {
    const django = await load('django');
    // docs/engine/performance.md: settle_p50 <= 20 and live anon <= 150 MB/MLOC
    // are ripgrep targets. Django's measured values are regression bounds only.
    for (const name of ['settle_p50_ms', 'live_anon_mb_per_mloc']) {
      const pinned = django.metrics[name];
      expect(pinned, name).toBeDefined();
      expect(pinned.target, name).toBeUndefined();
      expect(pinned.tolerance, name).toBeGreaterThan(0);
      expect(pinned.better, name).toBe('lower');
      expect(pinned.value, name).toBeGreaterThan(0);
    }
    expect(Object.keys(django.metrics).length).toBeGreaterThan(0);
  });

  it('ripgrep still carries its settle_p50 and live anon ceilings', async () => {
    const ripgrep = await load('ripgrep');
    expect(ripgrep.metrics.settle_p50_ms.target).toBe(20);
    expect(ripgrep.metrics.live_anon_mb_per_mloc.target).toBe(150);
  });
});

describe('re-pinned django baseline still gates real regressions', () => {
  const loadDjango = async () => {
    const b = await load('django');
    return { baseline: b, metrics: Object.keys(b.metrics) };
  };

  const steadyState = (b: Baseline, names: string[]): Result => {
    const result: Result = { corpus: b.corpus, metrics: {} };
    for (const name of names) {
      const pinned = b.metrics[name];
      // Tiny drift within tolerance, so a target would not be the only thing
      // making this pass. settle_p50_ms = 22.1 is above the old <= 20 ceiling.
      const drift = name === 'settle_p50_ms' ? 0.11 : pinned.value * (pinned.tolerance / 10);
      result.metrics[name] =
        pinned.better === 'higher' ? pinned.value - drift : pinned.value + drift;
    }
    return result;
  };

  it('passes the measured steady state', async () => {
    const { baseline: b, metrics } = await loadDjango();
    expect(b.metrics.settle_p50_ms.value).toBe(21.99);
    expect(failed(compare(steadyState(b, metrics), b))).toBe(false);
  });

  it('fails a genuine settle_p50 regression past tolerance', async () => {
    const { baseline: b, metrics } = await loadDjango();
    const result = steadyState(b, metrics);
    // Far beyond the pinned value and its 50% tolerance, not merely above 20.
    result.metrics.settle_p50_ms = b.metrics.settle_p50_ms.value * 1.6;
    const rows = compare(result, b);
    expect(
      rows.some((r) => r.metric === 'settle_p50_ms' && r.verdict === 'regressed'),
      JSON.stringify(rows.filter((r) => r.metric === 'settle_p50_ms')),
    ).toBe(true);
    expect(failed(rows)).toBe(true);
  });

  it('fails a genuine live anon regression past tolerance', async () => {
    const { baseline: b, metrics } = await loadDjango();
    const result = steadyState(b, metrics);
    result.metrics.live_anon_mb_per_mloc = b.metrics.live_anon_mb_per_mloc.value * 1.6;
    expect(failed(compare(result, b))).toBe(true);
  });
});
