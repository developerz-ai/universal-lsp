import { describe, expect, it } from 'bun:test';
import { mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { fakeGh } from './gh-fake.ts';
import { ciReport } from './pr-ci.ts';
import { called, github, HEAD, OTHER, REPO, type World } from './pr-world.ts';

describe('bin/pr ci', () => {
  const world = (status = 'completed'): World => ({
    runs: [
      {
        id: 11,
        name: 'Micro',
        status,
        conclusion: status === 'completed' ? 'failure' : null,
        html_url: 'r11',
      },
      { id: 12, name: 'CI', status: 'completed', conclusion: 'success', html_url: 'r12' },
    ],
    jobs: {
      '11': [
        { id: 5, name: 'Micro gate', status: 'completed', conclusion: 'failure', html_url: 'j5' },
        { id: 6, name: 'Build', status: 'completed', conclusion: 'success', html_url: 'j6' },
      ],
      '12': [{ id: 7, name: 'Unit', status: 'completed', conclusion: 'success', html_url: 'j7' }],
    },
    log: readFileSync(join(import.meta.dir, '../fixtures/ci-logs/micro-gate.log'), 'utf8'),
  });

  it("digests each failed job of the head's runs and saves the re-pin block", async () => {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-ci-'));
    try {
      const fake = fakeGh(github(world()));
      expect(await ciReport(fake.deps, REPO, 7, { rerun: false, saveDir: dir })).toBe(1);
      expect(fake.calls[1]).toEqual([
        'api',
        `repos/acme/widget/actions/runs?head_sha=${HEAD}&per_page=100&page=1`,
      ]);
      expect(called(fake.calls, 'run view')).toEqual([
        ['run', 'view', '11', '--repo', 'acme/widget', '--job', '5', '--log-failed'],
      ]);
      expect(fake.out[0]).toBe(`CI on ${HEAD}: 2 workflow run(s), 1 failed, 0 still running`);
      expect(fake.out).toContain('✖ Micro / Micro gate — failure — j5');
      expect(fake.out).toContain(
        '   | types_python.allocs | 89023 | 13524 | -84.8% | ±2% | improved (re-pin) |',
      );
      const saved = join(dir, '11-5-repin-1.json');
      expect(fake.out.slice(-2)).toEqual([
        `   re-pin block saved: ${saved}`,
        `   it replaces bench/baselines/micro.json: cp ${saved} bench/baselines/micro.json`,
      ]);
      expect(JSON.parse(readFileSync(saved, 'utf8')).corpus).toBe('micro');
      expect(called(fake.calls, 'run rerun')).toEqual([]);
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('follows the pages of a run with more than 100 jobs', async () => {
    const jobs = Array.from({ length: 101 }, (_, i) => ({
      id: 100 + i,
      name: `shard ${i}`,
      status: 'completed',
      conclusion: i === 100 ? 'failure' : 'success',
      html_url: `j${i}`,
    }));
    const fake = fakeGh(github({ ...world(), jobs: { '11': jobs }, log: '' }));
    expect(await ciReport(fake.deps, REPO, 7, { rerun: false, sha: OTHER })).toBe(1);
    expect(fake.out).toContain('✖ Micro / shard 100 — failure — j100');
    expect(called(fake.calls, 'api repos/acme/widget/actions/runs/11/jobs')).toHaveLength(2);
  });

  it('names a re-pin target the log made up as data, never as a command', async () => {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-pr-ci-'));
    try {
      const hostile = world().log?.replace(
        'bench/baselines/micro.json',
        'bench/baselines/nope.json',
      );
      const fake = fakeGh(github({ ...world(), log: hostile as string }));
      await ciReport(fake.deps, REPO, 7, { rerun: false, saveDir: dir });
      expect(fake.out.at(-1)).toBe(
        '   it names no file of bench/baselines/ as its baseline: compare it by hand',
      );
      expect(fake.out.join('\n')).not.toContain('cp ');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
  });

  it('--rerun-failed reruns a finished run and refuses one still running', async () => {
    const done = fakeGh(github({ ...world(), log: '' }));
    await ciReport(done.deps, REPO, 7, { rerun: true, sha: OTHER });
    expect(called(done.calls, 'run rerun')).toEqual([
      ['run', 'rerun', '11', '--repo', 'acme/widget', '--failed'],
    ]);
    const running = fakeGh(github({ ...world('in_progress'), log: '' }));
    await ciReport(running.deps, REPO, 7, { rerun: true, sha: OTHER });
    expect(called(running.calls, 'run rerun')).toEqual([]);
    expect(running.out.at(-1)).toContain('NOT RERUN Micro (11): still in_progress');
  });

  it('--full prints one whole job log, cleaned', async () => {
    const fake = fakeGh(github({ ...world(), log: 'CI\tStep\t2026-01-01T00:00:00Z hello\n' }));
    expect(await ciReport(fake.deps, REPO, 7, { rerun: false, full: 'Unit' })).toBe(0);
    expect(called(fake.calls, 'run view')).toEqual([
      ['run', 'view', '12', '--repo', 'acme/widget', '--job', '7', '--log'],
    ]);
    expect(fake.out).toEqual(['hello', '']);
  });
});
