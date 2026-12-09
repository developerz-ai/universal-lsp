import { describe, expect, it } from 'bun:test';

import { billedMinutes, coverageNote, jobsPath, minutesTable, type RunJob } from './ci-minutes.ts';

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

describe('the report window and its coverage', () => {
  const window = {
    start: Date.parse('2026-12-02T00:00:00Z'),
    end: Date.parse('2026-12-03T00:00:00Z'),
  };

  it('counts a job by when it completed: a run started the day before still counts', () => {
    const rows = billedMinutes(
      [
        job('CI', 'long', '2026-12-01T23:50:00Z', '2026-12-02T00:10:00Z'), // in: completed inside
        job('CI', 'early', '2026-12-01T10:00:00Z', '2026-12-01T10:05:00Z'), // out: before
        job('CI', 'late', '2026-12-03T00:00:00Z', '2026-12-03T00:05:00Z'), // out: next report's
      ],
      window,
    );
    expect(rows).toEqual([{ workflow: 'CI', job: 'long', runs: 1, minutes: 20 }]);
  });

  it('bills every attempt of a re-run job', () => {
    const rows = billedMinutes(
      [
        job('CI', 'flaky', '2026-12-02T10:00:00Z', '2026-12-02T10:03:00Z'), // attempt 1
        job('CI', 'flaky', '2026-12-02T11:00:00Z', '2026-12-02T11:02:00Z'), // attempt 2
      ],
      window,
    );
    expect(rows).toEqual([{ workflow: 'CI', job: 'flaky', runs: 2, minutes: 5 }]);
  });

  it('asks the jobs endpoint for every attempt, not only the latest', () => {
    expect(jobsPath(42)).toContain('filter=all');
  });

  it('says when the run listing was capped instead of passing a partial total as whole', () => {
    expect(coverageNote(250, 250)).toBe('');
    expect(coverageNote(600, 1450)).toBe(
      '**partial**: jobs of 600 of 1450 runs; the API budget caps one report, so run it more often or with fewer --days',
    );
  });
});
