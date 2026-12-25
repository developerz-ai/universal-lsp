import { describe, expect, it } from 'bun:test';

import {
  aggressive,
  classify,
  isIdle,
  killBetween,
  labels,
  QUIET_MS,
  refuseUnsupported,
  retryAfter,
  schedule,
  waitToAskAgain,
} from './plan.ts';

describe('a repository in the report', () => {
  it('is its dominant language and size class, prose and config aside', () => {
    const paths = ['a.rb', 'b.rb', 'c.ts', ...Array.from({ length: 9 }, (_, i) => `d${i}.md`)];
    expect(classify(paths)).toEqual({ language: 'ruby', size: 'small', files: 12 });
    expect(classify(Array.from({ length: 600 }, (_, i) => `x${i}.hpp`)).size).toBe('medium');
    expect(classify(Array.from({ length: 5000 }, (_, i) => `x${i}.go`)).size).toBe('large');
  });

  it('is markdown when no file is code, and a tie never depends on the listing order', () => {
    expect(classify(['README.md', 'docs/a.md']).language).toBe('markdown');
    expect(classify(['a.py', 'b.rs']).language).toBe('python');
    expect(classify(['b.rs', 'a.py']).language).toBe('python');
    expect(classify(['Makefile', 'x.TS']).language).toBe('typescript');
  });

  it('is never named: repeats of a class are numbered', () => {
    const ruby = { language: 'ruby', size: 'large' as const, files: 1 };
    const ts = { language: 'typescript', size: 'small' as const, files: 1 };
    expect(labels([ruby, ts, ruby, ruby])).toEqual([
      'ruby-large',
      'typescript-small',
      'ruby-large-2',
      'ruby-large-3',
    ]);
  });
});

describe('the scenario schedule', () => {
  const plan = (o: Partial<Parameters<typeof schedule>[0]> = {}) =>
    schedule({
      minutes: 60,
      repos: 10,
      upgrade: true,
      switchable: [0, 1, 2],
      switchEveryMs: 180_000,
      ...o,
    });

  it('upgrades early, kills twice, and switches branches in turn between them', () => {
    const events = plan();
    expect(events.filter((e) => e.kind === 'upgrade').map((e) => e.atMs)).toEqual([288_000]);
    expect(events.filter((e) => e.kind === 'daemon-kill').map((e) => e.atMs)).toEqual([
      1_260_000, 2_520_000,
    ]);
    const switches = events.filter((e) => e.kind === 'branch-switch');
    expect(switches.length).toBeGreaterThan(15);
    expect(switches.slice(0, 4).map((e) => e.repo)).toEqual([0, 1, 2, 0]);
    expect(events.map((e) => e.atMs)).toEqual([...events.map((e) => e.atMs)].sort((a, b) => a - b));
  });

  it('keeps every switch clear of a kill and of the upgrade, and inside the run', () => {
    const events = plan({ switchEveryMs: 10_000 });
    const fixed = events.filter((e) => e.kind !== 'branch-switch');
    for (const s of events.filter((e) => e.kind === 'branch-switch')) {
      for (const f of fixed) expect(Math.abs(s.atMs - f.atMs)).toBeGreaterThanOrEqual(QUIET_MS);
      expect(s.atMs).toBeLessThan(3_600_000 - QUIET_MS);
    }
  });

  it('has no upgrade without an old binary and no switch without history', () => {
    const events = plan({ upgrade: false, switchable: [] });
    expect(events.map((e) => e.kind)).toEqual(['daemon-kill', 'daemon-kill']);
  });

  it('refuses a run with no length', () => {
    for (const minutes of [0, -1, Number.NaN]) expect(() => plan({ minutes })).toThrow('minutes');
  });
});

describe('the idle cohort', () => {
  const cycle = { activeMs: 180_000, idleMs: 330_000 };

  it('is every second repository; the others never pause', () => {
    const idleAt = (repo: number) =>
      Array.from({ length: 120 }, (_, s) => isIdle(repo, s * 30_000, cycle)).some(Boolean);
    expect([0, 2, 4].map(idleAt)).toEqual([false, false, false]);
    expect([1, 3, 5].map(idleAt)).toEqual([true, true, true]);
  });

  it('is quiet for the idle part of each period, and not in step', () => {
    const quiet = Array.from({ length: 510 }, (_, s) => isIdle(1, s * 1000, cycle)).filter(Boolean);
    expect(quiet).toHaveLength(330);
    const startsOf = (repo: number) =>
      Array.from({ length: 510 }, (_, s) => s).find(
        (s) => isIdle(repo, s * 1000, cycle) && !isIdle(repo, (s - 1) * 1000, cycle),
      );
    expect(startsOf(1)).not.toBe(startsOf(3));
  });
});

describe('the aggressive neighbour', () => {
  it('floods in alternate 5-minute windows', () => {
    expect([0, 299_999, 300_000, 599_999, 600_000].map(aggressive)).toEqual([
      true,
      true,
      false,
      false,
      true,
    ]);
  });
});

describe('an answer that asks to be asked again', () => {
  it('is a workspace still loading, or a partial answer, with the wait it names', () => {
    const loading = 'status: error\nsummary: x\ncause: still loading\nretry: after 2s, same call\n';
    expect(retryAfter(loading)).toEqual({ why: 'loading', seconds: 2 });
    const partial = 'status: partial\nsummary: 1 matches\nindex: epoch 2\nretry_after: 1s\n';
    expect(retryAfter(partial)).toEqual({ why: 'partial', seconds: 1 });
  });

  it('is never a complete answer, whatever its text quotes', () => {
    expect(retryAfter('status: ok\nsummary: 1 matches\n')).toBeNull();
    expect(retryAfter('status: ok\n  retry_after: 1s\n')).toBeNull();
    expect(retryAfter('status: ok\nretry_after: 1s\n')).toBeNull();
  });
});

describe('asking again near the end of the run', () => {
  it('waits what the answer asked for, unless the run is over by then', () => {
    expect(waitToAskAgain(1, 98_900, 100_000)).toBe(1000);
    // 100 ms are left: neither a shorter wait than asked for, nor a call after the end.
    expect(waitToAskAgain(1, 99_900, 100_000)).toBeNull();
    expect(waitToAskAgain(1, 99_000, 100_000)).toBeNull();
    expect(waitToAskAgain(0, 100_001, 100_000)).toBeNull();
  });
});

describe('a run the soak cannot measure', () => {
  const ok = { platform: 'linux', repos: 2, uid: 1000, watchLimit: true };

  it('is refused before anything starts: another host, one repository, root with a watch limit', () => {
    expect(() => refuseUnsupported(ok)).not.toThrow();
    expect(() => refuseUnsupported({ ...ok, platform: 'darwin' })).toThrow('Linux only');
    expect(() => refuseUnsupported({ ...ok, repos: 1 })).toThrow('at least two repositories');
    expect(() => refuseUnsupported({ ...ok, uid: 0 })).toThrow('as root');
    expect(() => refuseUnsupported({ ...ok, uid: 0, watchLimit: false })).not.toThrow();
  });
});

describe('the first answer after a kill', () => {
  it('is the first to a call sent after the last answered one, with a kill in between', () => {
    // Kills at 100 s and 200 s; the session last got an answer to a call sent at 150 s.
    expect(killBetween([100_000, 200_000], 150_000, 201_000)).toBe(true);
    expect(killBetween([100_000, 200_000], 150_000, 190_000)).toBe(false);
    // Answered after the second kill: this one is an answer like any other.
    expect(killBetween([100_000, 200_000], 210_000, 500_000)).toBe(false);
    // A call sent before the kill and answered just before the daemon died.
    expect(killBetween([100_000], 100_000, 100_500)).toBe(true);
  });
});
