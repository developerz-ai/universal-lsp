import { describe, expect, it } from 'bun:test';

import { GATE_STEPS, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';

/**
 * Drift between the local gate and CI is invisible until it costs a day, so
 * assert it. A check that exists only in CI makes agents push red repeatedly and
 * blame the flake; a check that exists only locally means CI is not a gate.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();

/** [job id, job body] for each job under the workflow's top-level `jobs:`. */
function jobBlocks(workflow: string): Array<[string, string]> {
  const jobsBlock = workflow.slice(workflow.indexOf('\njobs:\n'));
  const starts = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)];
  return starts.map((m, i) => [
    m[1] as string,
    jobsBlock.slice(m.index, starts[i + 1]?.index ?? jobsBlock.length),
  ]);
}

describe('CI parity', () => {
  it('CI runs every command bin/check runs', () => {
    const missing = GATE_STEPS.filter((s) => !ci.includes(stepCommand(s))).map(stepCommand);
    expect(missing).toEqual([]);
  });

  it('CI pins runners deliberately', () => {
    // Changing where CI runs means changing this assertion in the same commit,
    // with a human deciding. A "temporary" runner switch nobody reverses is how
    // a repo's required check goes absent rather than red.
    const runners = [...ci.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect(runners.length).toBeGreaterThan(0);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest']);
  });

  it('every CI job carries a timeout — a hung job holds the merge and teaches nothing', () => {
    // Scan the jobs block only: `on:` also has two-space keys, and counting
    // those made this assertion pass or fail for the wrong reason.
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const timeouts = [...jobsBlock.matchAll(/^ {4}timeout-minutes:/gm)];

    expect(jobs.length).toBeGreaterThan(0);
    expect(timeouts.length).toBe(jobs.length);
  });

  it('every job that configures restores the dependency cache keyed on the pins', () => {
    // Third-party code is fetched at configure time (cmake/ThirdParty.cmake). A job
    // that configures without the cache re-downloads every archive on every run;
    // a key that ignores the manifest serves a cache from before a re-pin.
    for (const file of ['ci.yml', 'release.yml']) {
      const text = file === 'ci.yml' ? ci : release;
      expect(text).toMatch(/^ {2}CPM_SOURCE_CACHE: \S+$/m);
      for (const [job, body] of jobBlocks(text)) {
        if (!/cmake --preset|bin\/check/.test(body)) continue;
        const restore = body.indexOf('actions/cache/restore@');
        expect({ file, job, restores: restore >= 0 }).toEqual({ file, job, restores: true });
        expect(body.slice(restore)).toContain("hashFiles('third_party/manifest.json'");
        expect(body.slice(restore)).toMatch(/path: \$\{\{ env\.CPM_SOURCE_CACHE \}\}/);
      }
    }
  });

  it('the dependency cache is saved from main only', () => {
    const saves = [
      ...`${ci}\n${release}`.matchAll(
        /^ {6}- (?:name: .*\n {8}if: (.*)\n {8})?uses: actions\/cache(\/save)?@/gm,
      ),
    ];
    expect(saves.filter((m) => m[2] === undefined)).toEqual([]); // no read-write actions/cache
    for (const m of saves) expect(m[1]).toContain("github.ref == 'refs/heads/main'");
    expect(saves.length).toBeGreaterThan(0);
  });

  it('the aggregate job needs every other job, so a new job cannot be forgotten', () => {
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const aggregate = jobsBlock.match(/^ {4}needs: \[([^\]]+)\]/m)?.[1] ?? '';
    const needed = aggregate.split(',').map((s) => s.trim());

    // Every job except the aggregate itself must be in its needs list.
    expect(jobs.filter((j) => j !== 'ci' && !needed.includes(j))).toEqual([]);
  });
});
