import { describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { commandText, markdownTrend, readHistory, trend } from './trend.ts';

const history = [
  { run: '2026-12-03_bbb', metrics: { noop_sync_ms: 110, cache_mb: 10 } },
  { run: '2026-12-01_aaa', metrics: { noop_sync_ms: 100 } },
  { run: '2026-12-05_ccc', metrics: { noop_sync_ms: 90, cache_mb: 10 } },
];

describe('perf trend', () => {
  it('escapes annotation text so an artifact cannot start another workflow command', () => {
    const forged = 'x\n::add-mask::secret\r\n50%';
    const escaped = commandText(forged);
    expect(escaped).not.toContain('\n');
    expect(escaped).not.toContain('\r');
    expect(escaped).toBe('x%0A::add-mask::secret%0D%0A50%25');
  });

  it('lines up history oldest first, this run last, against the median', () => {
    const rows = trend(history, { run: 'this run', metrics: { noop_sync_ms: 105, cache_mb: 10 } });
    expect(rows[0]).toEqual({
      metric: 'noop_sync_ms',
      values: [100, 110, 90, 105],
      median: 100,
      drift: 0.050000000000000044,
      alert: false,
    });
    expect(rows[1]?.values).toEqual([null, 10, 10, 10]);
  });

  it('alerts past ±10% from the median, either way, and never on a new metric', () => {
    const rows = trend(history, {
      run: 'this run',
      metrics: { noop_sync_ms: 89, cache_mb: 11.5, settle_p50_ms: 9 },
    });
    expect(rows.map((r) => r.alert)).toEqual([true, true, false]);
    expect(rows[2]?.drift).toBeNull();
  });

  it('renders a table with the alert marked', () => {
    const rows = trend(history, { run: 'this run', metrics: { noop_sync_ms: 150 } });
    const md = markdownTrend('ripgrep', history, rows);
    expect(md).toContain('| metric | 2026-12-01 | 2026-12-03 | 2026-12-05 | this run |');
    expect(md).toContain('| noop_sync_ms | 100 | 110 | 90 | 150 | +50.0% | ⚠ past ±10% |');
  });

  it('reads the runs that carry this corpus and skips the rest', () => {
    const dir = mkdtempSync(join(tmpdir(), 'trend-'));
    try {
      mkdirSync(join(dir, '2026-12-01_aaa'));
      writeFileSync(
        join(dir, '2026-12-01_aaa', 'django.json'),
        JSON.stringify({ corpus: 'django', metrics: { a: 1 } }),
      );
      mkdirSync(join(dir, '2026-12-02_bbb')); // its artifact expired
      mkdirSync(join(dir, '2026-12-03_ccc'));
      writeFileSync(join(dir, '2026-12-03_ccc', 'django.json'), '{ not json');
      mkdirSync(join(dir, '2026-12-04_ddd'));
      writeFileSync(
        join(dir, '2026-12-04_ddd', 'django.json'),
        JSON.stringify({ corpus: 'django', metrics: { a: 'bad' } }),
      );
      const skipped: string[] = [];
      expect(readHistory(dir, 'django', skipped)).toEqual([
        { run: '2026-12-01_aaa', metrics: { a: 1 } },
      ]);
      expect(skipped.length).toBe(2);
      expect(skipped.some((s) => s.startsWith('2026-12-03_ccc'))).toBe(true);
      expect(skipped.some((s) => s.includes('metric a is not a finite number'))).toBe(true);
      expect(readHistory(join(dir, 'none'), 'django')).toEqual([]);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });
});
