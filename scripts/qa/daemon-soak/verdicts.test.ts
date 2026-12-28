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

/** An answer 5 ms after its request, unless `sentS` says otherwise. */
const sample = (o: Partial<Sample> = {}): Sample => ({
  repo: 'ruby-small',
  sentS: (o.atS ?? 10) - 0.005,
  atS: 10,
  ms: 5,
  tool: 'search',
  kind: 'steady',
  binary: 'new',
  retries: 0,
  ...o,
});
const kill: EventRecord = { kind: 'daemon-kill', atS: 100, ms: 3, ok: true, detail: 'pid 7' };
const kill2: EventRecord = { ...kill, atS: 200, detail: 'pid 8' };
const switched: EventRecord = {
  kind: 'branch-switch',
  atS: 300,
  repo: 'ruby-small',
  ms: 900,
  ok: true,
  detail: 'away',
};
const measure = (o: Partial<SoakMeasure> = {}): SoakMeasure => ({
  minutes: 60,
  repos: [{ label: 'ruby-small', files: 300 }],
  planned: { kills: 2, switches: 1 },
  samples: [
    sample(),
    sample({ atS: 120, kind: 'after-kill', ms: 900 }),
    sample({ atS: 210, kind: 'after-kill', ms: 700 }),
    sample({ atS: 900, kind: 'after-offload', ms: 400 }),
  ],
  stale: [],
  errors: [],
  incomplete: [],
  retried: [],
  losses: [],
  refused: 0,
  askedAfterKill: [
    { repo: 'ruby-small', killS: 100, atS: 101 },
    { repo: 'ruby-small', killS: 200, atS: 201 },
  ],
  events: [kill, kill2, switched],
  idles: [{ repo: 'ruby-small', offloaded: true }],
  memory: [],
  pidsAtKill: [7, 8],
  lastPid: 9,
  upgrade: { from: '0.5.0', to: '0.7.0', oldAnsweredAfter: 3, oldExitMs: 400, overlapMs: 9000 },
  watchLimit: {
    limit: 40,
    failure: null,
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
      '4 calls; asked again after 2 partial and 1 still-loading answers',
    );
  });

  it('fail a lost call, a stale answer and a lost session', () => {
    expect(failed(measure({ errors: ['x'] }))).toEqual(['fail: every call answered']);
    const stale = { repo: 'ruby-small', query: 'soak_x', atS: 9, answer: 'summary: 0 matches' };
    expect(failed(measure({ stale: [{ ...stale, binary: 'new' }] }))).toEqual([
      'fail: no stale answer',
    ]);
    expect(failed(measure({ stale: [{ ...stale, binary: 'old' }] }))).toEqual([]);
    expect(failed(measure({ losses: ['x'] }))).toEqual(['fail: no session lost']);
  });

  it('fail a kill some repository never came back from, and a run with no kill', () => {
    const two = measure({
      repos: [
        { label: 'ruby-small', files: 1 },
        { label: 'go-large', files: 1 },
      ],
      askedAfterKill: [
        ...measure().askedAfterKill,
        { repo: 'go-large', killS: 100, atS: 105 },
        { repo: 'go-large', killS: 200, atS: 205 },
      ],
    });
    expect(failed(two)).toEqual(['fail: every kill recovered, every repository served after it']);
    expect(soakChecks(two)[3]?.detail).toBe(
      '2: go-large after the kill at 100 s; go-large after the kill at 200 s',
    );
    // A repository idle from before the first kill to the end owes nothing.
    const idleToTheEnd = { ...two, askedAfterKill: measure().askedAfterKill };
    expect(failed(idleToTheEnd)).toEqual([]);
    expect(failed(measure({ events: [switched] }))).toEqual([
      'fail: every kill recovered, every repository served after it',
    ]);
    expect(failed(measure({ events: [{ ...kill, ok: false }, kill2, switched] }))).toHaveLength(1);
  });

  it('fail a run that dropped either planned kill', () => {
    for (const events of [
      [kill2, switched],
      [kill, switched],
    ])
      expect(failed(measure({ events }))).toEqual([
        'fail: every kill recovered, every repository served after it',
      ]);
    expect(soakChecks(measure({ events: [kill, switched] }))[3]?.detail).toBe(
      '1 of 2 planned kills ran',
    );
  });

  it('check each kill in its own interval: an answer after the second serves only the second', () => {
    // Asked at 110 s, after the first kill, and answered only at 210 s, after the second.
    const late = measure({
      samples: [
        sample(),
        sample({ atS: 210, kind: 'after-kill' }),
        sample({ atS: 900, kind: 'after-offload' }),
      ],
      askedAfterKill: [
        { repo: 'ruby-small', killS: 100, atS: 110 },
        { repo: 'ruby-small', killS: 200, atS: 201 },
      ],
    });
    expect(soakChecks(late)[3]?.detail).toBe('1: ruby-small after the kill at 100 s');
    // Asked too close to the second kill for its call to time out first: not owed.
    const close = {
      ...late,
      askedAfterKill: [
        { repo: 'ruby-small', killS: 100, atS: 150 },
        { repo: 'ruby-small', killS: 200, atS: 201 },
      ],
    };
    expect(failed(close)).toEqual([]);
  });

  it('count no answer to a request sent before the kill as served after it', () => {
    // Sent at 99.9 s, answered before the kill at 100 s, read from the pipe just after it.
    const buffered = sample({ sentS: 99.9, atS: 100.01 });
    const rest = [sample({ atS: 210, kind: 'after-kill' }), sample({ kind: 'after-offload' })];
    expect(soakChecks(measure({ samples: [buffered, ...rest] }))[3]?.detail).toBe(
      '1: ruby-small after the kill at 100 s',
    );
    const asked = sample({ sentS: 100.02, atS: 101, kind: 'after-kill' });
    expect(failed(measure({ samples: [buffered, asked, ...rest] }))).toEqual([]);
  });

  it('fail a run in which no idle workspace was offloaded', () => {
    expect(failed(measure({ idles: [{ repo: 'ruby-small', offloaded: false }] }))).toEqual([
      'fail: idle workspaces offloaded and reloaded',
    ]);
  });

  it('call offload a gap when no idle period ended, a switch a gap when none could run', () => {
    expect(failed(measure({ idles: [] }))).toEqual(['gap: idle workspaces offloaded and reloaded']);
    expect(failed(measure({ planned: { kills: 2, switches: 0 }, events: [kill, kill2] }))).toEqual([
      'gap: every branch switch settled',
    ]);
    // Planned and never run is no gap.
    expect(failed(measure({ events: [kill, kill2] }))).toEqual([
      'fail: every branch switch settled',
    ]);
  });

  it('fail a call still waiting on a retry when the run ended, unless the end cut it short', () => {
    const stuck = { repo: 'ruby-small', why: 'loading' as const, askedS: 3000, detail: 'search x' };
    expect(failed(measure({ incomplete: [stuck] }))).toEqual(['fail: every call answered']);
    expect(soakChecks(measure({ incomplete: [stuck] }))[0]?.detail).toBe(
      '1: ruby-small: search x still loading since 3000 s when the run ended',
    );
    const cut = { ...stuck, askedS: 3590 };
    expect(failed(measure({ incomplete: [cut] }))).toEqual([]);
    expect(soakChecks(measure({ incomplete: [cut] }))[0]?.detail).toContain(
      '1 cut short by the end of the run',
    );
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
    expect(failed(measure({ events: [kill, kill2, stuck] }))).toEqual([
      'fail: every branch switch settled',
    ]);
    expect(failed(measure({ lastPid: null }))).toEqual(['fail: a daemon serves at the end']);
  });

  it('fail a daemon that threw away what its cache had saved', () => {
    expect(failed(measure({ refused: 2 }))).toEqual([
      'fail: what was saved is gone on from',
    ]);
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

  it('fail a watch-limit daemon that could not start although everything it needs is there', () => {
    const w = measure().watchLimit as Exclude<SoakMeasure['watchLimit'], string | null>;
    const failure = 'the daemon in the user namespace never listened: exit 1: setpriv: x';
    expect(failed(measure({ watchLimit: { ...w, failure } }))).toEqual([
      'fail: watch limit exhausted',
    ]);
    expect(soakChecks(measure({ watchLimit: { ...w, failure } })).at(-1)?.detail).toBe(failure);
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
      recoveryMax: 50,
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
      repos: [
        { label: 'a', files: 1 },
        { label: 'b', files: 1 },
      ],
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
      // a's quiet answer at 10 s is the flooding neighbour's own: not a neighbour row's.
      { event: 'none, neighbour aggressive', windows: 0, calls: 1, p50: 3, p99: 3 },
      { event: 'none, neighbour ordinary', windows: 0, calls: 0, p50: null, p99: null },
    ]);
  });

  it('renders every section, whatever is missing', () => {
    const text = soakMarkdown(measure({ memory: [], events: [] }));
    for (const section of ['Per repository', 'Daemon memory', 'Interference', 'Events', 'Checks'])
      expect(text).toContain(section);
  });
});
