import { describe, expect, it } from 'bun:test';

import {
  billedMinutes,
  collect,
  coverageNote,
  jobsPath,
  minutesTable,
  type RunJob,
  utcDayWindow,
} from './ci-minutes.ts';

describe('fixed UTC day windows', () => {
  it('covers whole UTC days ending at today 00:00Z, whatever time the job ran', () => {
    const first = utcDayWindow(Date.parse('2026-12-03T05:24:00Z'), 1);
    const second = utcDayWindow(Date.parse('2026-12-04T05:28:00Z'), 1);
    expect(new Date(first.start).toISOString()).toBe('2026-12-02T00:00:00.000Z');
    expect(new Date(first.end).toISOString()).toBe('2026-12-03T00:00:00.000Z');
    // Consecutive reports tile the timeline: no gap, no overlap.
    expect(second.start).toBe(first.end);
  });
});

describe('collecting under a request budget', () => {
  const window = {
    start: Date.parse('2026-12-02T00:00:00Z'),
    end: Date.parse('2026-12-03T00:00:00Z'),
  };
  type FakeRun = { id: number; name: string; created_at: string; updated_at: string };
  const listing = (runs: FakeRun[]) => ({ total_count: runs.length, workflow_runs: runs });
  const jobs = (n: number, total = n) => ({
    total_count: total,
    jobs: Array.from({ length: n }, (_, i) => ({
      name: `j${i}`,
      started_at: '2026-12-02T10:00:00Z',
      completed_at: '2026-12-02T10:01:00Z',
    })),
  });
  const run = (id: number, created: string, updated: string): FakeRun => ({
    id,
    name: 'CI',
    created_at: created,
    updated_at: updated,
  });

  it('finds a run created days ago but re-run in the window, and skips runs idle in it', async () => {
    const runs = [
      run(1, '2026-12-02T09:00:00Z', '2026-12-02T10:00:00Z'),
      run(2, '2026-11-29T09:00:00Z', '2026-12-02T11:00:00Z'), // re-run today
      run(3, '2026-11-28T09:00:00Z', '2026-11-28T09:30:00Z'), // idle in the window
    ];
    const asked: string[] = [];
    const got = await collect(
      async (path) => {
        asked.push(path);
        if (path.includes('/runs?')) return listing(path.includes('&page=1') ? runs : []);
        return jobs(1);
      },
      window,
      100,
    );
    expect(got.jobs).toHaveLength(2);
    expect(asked.filter((p) => p.includes('/jobs?'))).toHaveLength(2);
    expect(got.note).toBe('');
  });

  it('counts every request, job pages included, and reports a partial read instead of failing', async () => {
    const runs = Array.from({ length: 5 }, (_, i) =>
      run(i + 1, '2026-12-02T09:00:00Z', '2026-12-02T10:00:00Z'),
    );
    let requests = 0;
    const got = await collect(
      async (path) => {
        requests++;
        if (path.includes('/runs?')) return listing(path.includes('&page=1') ? runs : []);
        // 101 jobs across attempts: two pages per run.
        return path.includes('&page=1') ? jobs(100, 101) : jobs(1, 101);
      },
      window,
      6,
    );
    expect(requests).toBeLessThanOrEqual(6);
    expect(got.note).toContain('**partial**');
    expect(got.note).toMatch(/jobs of \d of 5 runs/);
  });

  // A full first page whose oldest run predates the discovery cutoff stops the
  // listing; a run on page two created earlier still and re-run inside the
  // window is never seen, so the report must say what it cannot cover.
  it('states the lookback limit when the listing stopped at the cutoff with a full page', async () => {
    const full = Array.from({ length: 100 }, (_, i) =>
      run(i + 1, i < 99 ? '2026-12-02T09:00:00Z' : '2026-11-20T09:00:00Z', '2026-12-02T10:00:00Z'),
    );
    const got = await collect(
      async (path) => {
        if (path.includes('/runs?'))
          return listing(
            path.includes('&page=1')
              ? full
              : [run(500, '2026-11-01T09:00:00Z', '2026-12-02T12:00:00Z')],
          );
        return jobs(1);
      },
      window,
      1000,
    );
    expect(got.note).toContain('created before 2026-11-25');
    expect(got.note).toContain('not counted');
  });

  // GitHub answers a filtered listing with at most 1,000 runs: past that the
  // next page is empty although older runs exist. Not the budget, not done.
  it('marks the total partial when the listing hit GitHub’s 1,000-run cap', async () => {
    const full = (page: number) =>
      Array.from({ length: 100 }, (_, i) =>
        run(page * 1000 + i, '2026-12-02T09:00:00Z', '2026-12-01T10:00:00Z'),
      );
    const got = await collect(
      async (path) => {
        if (!path.includes('/runs?')) return jobs(1);
        const page = Number(/&page=(\d+)/.exec(path)?.[1]);
        return {
          total_count: 4000,
          workflow_runs: page <= 10 ? full(page) : [],
        };
      },
      window,
      5000,
    );
    expect(got.note).toContain('1,000');
    expect(got.note).toContain('partial');
  });

  it('says nothing about the lookback when the listing ran out on its own', async () => {
    const got = await collect(
      async (path) =>
        path.includes('/runs?')
          ? listing(
              path.includes('&page=1')
                ? [run(1, '2026-12-02T09:00:00Z', '2026-12-02T10:00:00Z')]
                : [],
            )
          : jobs(1),
      window,
      100,
    );
    expect(got.note).toBe('');
  });

  // Runs created after the window's end cannot have jobs completed in it, and
  // bounding the listing there keeps a run created mid-report from shifting
  // pages; a run seen on two pages anyway is billed once.
  it('lists runs created up to the window end only, and fetches each run id once', async () => {
    const r1 = run(1, '2026-12-02T09:00:00Z', '2026-12-02T10:00:00Z');
    const page1 = Array.from({ length: 100 }, (_, i) =>
      i === 99 ? r1 : run(i + 2, '2026-12-02T09:30:00Z', '2026-12-02T10:00:00Z'),
    );
    const asked: string[] = [];
    const got = await collect(
      async (path) => {
        asked.push(path);
        if (path.includes('/runs?')) return listing(path.includes('&page=1') ? page1 : [r1]);
        return jobs(1);
      },
      window,
      1000,
    );
    for (const p of asked.filter((x) => x.includes('/runs?')))
      expect(decodeURIComponent(p)).toContain('created=<=2026-12-03T00:00:00Z');
    expect(asked.filter((p) => p.includes('/runs/1/jobs'))).toHaveLength(1);
    expect(got.jobs).toHaveLength(100);
  });

  it('keeps at most 8 job requests in flight and never exceeds the budget', async () => {
    const runs = Array.from({ length: 40 }, (_, i) =>
      run(i + 1, '2026-12-02T09:00:00Z', '2026-12-02T10:00:00Z'),
    );
    let inFlight = 0;
    let peak = 0;
    let requests = 0;
    const got = await collect(
      async (path) => {
        requests++;
        if (path.includes('/runs?')) return listing(path.includes('&page=1') ? runs : []);
        inFlight++;
        peak = Math.max(peak, inFlight);
        await new Promise<void>((resolve) => queueMicrotask(resolve)); // yield, no wall clock
        inFlight--;
        return jobs(1);
      },
      window,
      30,
    );
    expect(peak).toBeGreaterThan(1);
    expect(peak).toBeLessThanOrEqual(8);
    expect(requests).toBeLessThanOrEqual(30);
    expect(got.note).toContain('**partial**');
  });
});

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
      utcDayWindow(Date.parse('2026-12-03T05:00:00Z'), 1),
    );
    expect(md).toContain('3 billed minutes on 2026-12-02 (UTC)');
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
    expect(jobsPath(42, 1)).toContain('filter=all');
  });

  it('says when the run listing was capped instead of passing a partial total as whole', () => {
    expect(coverageNote(250, 250)).toBe('');
    expect(coverageNote(600, 1450)).toBe(
      '**partial**: jobs of 600 of 1450 runs active in the window; the request budget caps one report, so run it more often or with fewer --days',
    );
  });
});
