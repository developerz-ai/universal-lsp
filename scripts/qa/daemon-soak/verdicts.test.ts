import { describe, expect, it } from 'bun:test';

import {
  type EventRecord,
  interference,
  memoryRows,
  repoRows,
  type Sample,
  type SoakMeasure,
  soakChecks,
  soakMarkdown,
} from './verdicts.ts';

const sample = (o: Partial<Sample> = {}): Sample => ({
  repo: 'ruby-small',
  atS: 10,
  ms: 5,
  tool: 'search',
  kind: 'steady',
  binary: 'new',
  retries: 0,
  ...o,
});
const kill: EventRecord = { kind: 'daemon-kill', atS: 100, ms: 3, ok: true, detail: 'pid 7' };
const measure = (o: Partial<SoakMeasure> = {}): SoakMeasure => ({
  minutes: 60,
  repos: [{ label: 'ruby-small', files: 300 }],
  samples: [
    sample(),
    sample({ atS: 120, kind: 'after-kill' }),
    sample({ atS: 900, kind: 'after-offload', ms: 400 }),
  ],
  stale: [],
  errors: [],
  retried: [],
  unexplainedLosses: [],
  lastAskS: { 'ruby-small': 900, 'go-large': 900 },
  events: [kill],
  recoveries: [{ repo: 'ruby-small', ms: 900 }],
  idles: [{ repo: 'ruby-small', offloaded: true }],
  memory: [],
  pidsAtKill: [7],
  lastPid: 8,
  upgrade: { from: '0.5.0', to: '0.7.0', oldAnsweredAfter: 3, oldExitMs: 400, overlapMs: 9000 },
  watchLimit: {
    limit: 40,
    degraded: true,
    problem: 'watch limit reached',
    watchedMs: 20,
    unwatchedMs: 31_000,
    alive: true,
  },
  ...o,
});
const failed = (m: SoakMeasure) =>
  soakChecks(m)
    .filter((c) => c.verdict !== 'pass')
    .map((c) => `${c.verdict}: ${c.name}`);

describe('daemon soak verdicts', () => {
  it('pass an eventful, clean run', () => {
    expect(failed(measure())).toEqual([]);
  });

  it('count the answers that asked to be asked again, by why', () => {
    const retried = [
      { repo: 'ruby-small', why: 'partial' as const },
      { repo: 'ruby-small', why: 'partial' as const },
      { repo: 'ruby-small', why: 'loading' as const },
    ];
    expect(soakChecks(measure({ retried }))[0]?.detail).toBe(
      '3 calls; asked again after 2 partial and 1 still-loading answers',
    );
  });

  it('fail a lost call, a stale answer and a session that ended unexplained', () => {
    expect(failed(measure({ errors: ['x'] }))).toEqual(['fail: every call answered']);
    const stale = { repo: 'ruby-small', query: 'soak_x', atS: 9, answer: 'summary: 0 matches' };
    expect(failed(measure({ stale: [{ ...stale, binary: 'new' }] }))).toEqual([
      'fail: no stale answer',
    ]);
    expect(failed(measure({ stale: [{ ...stale, binary: 'old' }] }))).toEqual([]);
    expect(failed(measure({ unexplainedLosses: ['x'] }))).toEqual([
      'fail: no session lost unexplained',
    ]);
  });

  it('fail a kill some repository never came back from, and a run with no kill', () => {
    const two = measure({
      repos: [
        { label: 'ruby-small', files: 1 },
        { label: 'go-large', files: 1 },
      ],
    });
    expect(failed(two)).toEqual(['fail: every kill recovered, every repository served after it']);
    expect(soakChecks(two)[3]?.detail).toBe('1: go-large after the kill at 100 s');
    const idleToTheEnd = { ...two, lastAskS: { 'ruby-small': 900, 'go-large': 90 } };
    expect(failed(idleToTheEnd)).toEqual([]);
    expect(failed(measure({ events: [] }))).toEqual([
      'fail: every kill recovered, every repository served after it',
    ]);
    expect(failed(measure({ events: [{ ...kill, ok: false }] }))).toHaveLength(1);
  });

  it('fail a run in which no idle workspace was offloaded', () => {
    expect(failed(measure({ idles: [{ repo: 'ruby-small', offloaded: false }] }))).toEqual([
      'fail: idle workspaces offloaded and reloaded',
    ]);
  });

  it('fail a switch that never settled, and a daemon gone at the end', () => {
    const stuck: EventRecord = {
      kind: 'branch-switch',
      atS: 5,
      repo: 'ruby-small',
      ms: null,
      ok: false,
      detail: 'pending 9 files',
    };
    expect(failed(measure({ events: [kill, stuck] }))).toEqual([
      'fail: every branch switch settled',
    ]);
    expect(failed(measure({ lastPid: null }))).toEqual(['fail: a daemon serves at the end']);
  });

  it('fail an upgrade whose old daemon never left, or that changed nothing', () => {
    const up = measure().upgrade as NonNullable<SoakMeasure['upgrade']>;
    expect(failed(measure({ upgrade: { ...up, oldExitMs: null } }))).toEqual([
      'fail: upgrade with live sessions',
    ]);
    expect(failed(measure({ upgrade: { ...up, to: '0.5.0' } }))).toEqual([
      'fail: upgrade with live sessions',
    ]);
    expect(failed(measure({ upgrade: { ...up, oldAnsweredAfter: 0 } }))).toEqual([
      'fail: upgrade with live sessions',
    ]);
  });

  it('fail an upgrade after which a workspace the old daemon still writes never completes', () => {
    const up = measure().upgrade as NonNullable<SoakMeasure['upgrade']>;
    expect(failed(measure({ upgrade: { ...up, overlapMs: null } }))).toEqual([
      'fail: upgrade with live sessions',
    ]);
  });

  it('call a scenario that could not run a gap, never a pass', () => {
    expect(failed(measure({ upgrade: null, watchLimit: 'no passwordless sudo' }))).toEqual([
      'gap: upgrade with live sessions',
      'gap: watch limit exhausted',
    ]);
  });

  it('fail a watch limit that was never reached, or an edit never seen', () => {
    const w = measure().watchLimit as Exclude<SoakMeasure['watchLimit'], string | null>;
    expect(failed(measure({ watchLimit: { ...w, degraded: false } }))).toEqual([
      'fail: watch limit exhausted',
    ]);
    expect(failed(measure({ watchLimit: { ...w, unwatchedMs: null } }))).toEqual([
      'fail: watch limit exhausted',
    ]);
  });
});

describe('the report', () => {
  it('times steady answers of the new binary apart from reloads and the old binary', () => {
    const m = measure({
      samples: [
        sample({ ms: 2 }),
        sample({ ms: 4 }),
        sample({ ms: 999, binary: 'old' }),
        sample({ ms: 700, kind: 'after-offload' }),
        sample({ ms: 50, kind: 'after-kill' }),
      ],
    });
    expect(repoRows(m)[0]).toMatchObject({
      calls: 2,
      p50: 2,
      p99: 4,
      max: 4,
      reloadP50: 700,
      recoveryMax: 900,
    });
  });

  it('keeps the highest reading of each slice of the memory timeline', () => {
    const points = Array.from({ length: 100 }, (_, i) => ({
      atS: i * 36,
      rssKib: i === 50 ? 9000 : 100,
      anonKib: 50,
      load1: i === 3 ? 12 : 1,
      daemons: 1,
      loaded: i % 10 === 0 ? i : null,
    }));
    const rows = memoryRows(points, 10);
    expect(rows).toHaveLength(10);
    expect(rows.map((r) => r.rssKib).filter((r) => r === 9000)).toHaveLength(1);
    expect(rows[0]?.loaded).toBe(0);
    expect(rows[0]?.load1).toBe(12);
    expect(memoryRows([], 10)).toEqual([]);
  });

  it("times other repositories' answers after an event apart from quiet ones", () => {
    const sw: EventRecord = {
      kind: 'branch-switch',
      atS: 100,
      repo: 'a',
      ms: 9,
      ok: true,
      detail: '',
    };
    const m = measure({
      events: [sw],
      samples: [
        sample({ repo: 'a', atS: 110, ms: 500 }),
        sample({ repo: 'b', atS: 120, ms: 80 }),
        sample({ repo: 'b', atS: 159, ms: 40 }),
        sample({ repo: 'b', atS: 120, ms: 900, kind: 'after-switch' }),
        sample({ repo: 'b', atS: 200, ms: 3 }),
        sample({ repo: 'a', atS: 10, ms: 1 }),
      ],
    });
    expect(interference(m, 60)).toEqual([
      { event: 'branch-switch', windows: 1, calls: 2, p50: 40, p99: 80 },
      { event: 'none (quiet)', windows: 0, calls: 2, p50: 1, p99: 3 },
      { event: 'none, neighbour aggressive', windows: 0, calls: 2, p50: 1, p99: 3 },
      { event: 'none, neighbour ordinary', windows: 0, calls: 0, p50: null, p99: null },
    ]);
  });

  it('renders every section, whatever is missing', () => {
    const text = soakMarkdown(measure({ memory: [], events: [] }));
    for (const section of ['Per repository', 'Daemon memory', 'Interference', 'Events', 'Checks'])
      expect(text).toContain(section);
  });
});
