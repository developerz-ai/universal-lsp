import { describe, expect, it } from 'bun:test';

import { billedMinutes, minutesTable, type RunJob } from './ci-minutes.ts';

const job = (workflow: string, name: string, start: string, end: string | null): RunJob => ({
  workflow,
  name,
  started_at: start,
  completed_at: end,
});

describe('ci minutes', () => {
  it('rounds every job up to a whole minute, as GitHub bills it, and groups by workflow + job', () => {
    const rows = billedMinutes([
      job('CI', 'Build + test (gcc)', '2026-12-01T10:00:00Z', '2026-12-01T10:08:10Z'),
      job('CI', 'Build + test (gcc)', '2026-12-02T10:00:00Z', '2026-12-02T10:00:05Z'),
      job('CI', 'Aggregate CI', '2026-12-02T10:00:00Z', '2026-12-02T10:00:01Z'),
      job('Nightly QA', 'Soak (10 min)', '2026-12-02T03:00:00Z', '2026-12-02T03:14:00Z'),
    ]);
    expect(rows).toEqual([
      { workflow: 'Nightly QA', job: 'Soak (10 min)', runs: 1, minutes: 14 },
      { workflow: 'CI', job: 'Build + test (gcc)', runs: 2, minutes: 10 },
      { workflow: 'CI', job: 'Aggregate CI', runs: 1, minutes: 1 },
    ]);
  });

  it('skips jobs that never started or never finished, and zero-length skipped jobs', () => {
    expect(
      billedMinutes([
        job('CI', 'queued', '2026-12-01T10:00:00Z', null),
        job('CI', 'skipped', '2026-12-01T10:00:00Z', '2026-12-01T10:00:00Z'),
      ]),
    ).toEqual([]);
  });

  it('renders a table with the total first', () => {
    const md = minutesTable(
      billedMinutes([job('CI', 'b', '2026-12-01T10:00:00Z', '2026-12-01T10:02:30Z')]),
      7,
    );
    expect(md).toContain('3 billed minutes over the last 7 days');
    expect(md).toContain('| CI | b | 1 | 3 |');
  });
});
