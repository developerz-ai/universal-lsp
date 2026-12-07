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

interface Step {
  uses?: string;
  if?: string;
  with?: Record<string, unknown>;
}
interface Workflow {
  jobs: Record<string, { steps: Step[] }>;
}
const stepsOf = (yaml: string) =>
  Object.values((Bun.YAML.parse(yaml) as Workflow).jobs).flatMap((job) => job.steps);
const ciSteps = stepsOf(ci);
const allSteps = [...ciSteps, ...stepsOf(release)];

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

  it('the aggregate job needs every other job, so a new job cannot be forgotten', () => {
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const aggregate = jobsBlock.match(/^ {4}needs: \[([^\]]+)\]/m)?.[1] ?? '';
    const needed = aggregate.split(',').map((s) => s.trim());

    // Every job except the aggregate itself must be in its needs list.
    expect(jobs.filter((j) => j !== 'ci' && !needed.includes(j))).toEqual([]);
  });

  it('caches are restored on every run and saved only by a push to main', () => {
    // A PR that saves fills the cache quota with entries no other branch can read,
    // and evicts the main entries every branch restores from.
    // The combined action saves in its post step, on every event — never use it.
    expect(ciSteps.filter((s) => s.uses?.startsWith('actions/cache@'))).toEqual([]);

    const saves = ciSteps.filter((s) => s.uses?.startsWith('actions/cache/save@'));
    expect(saves.length).toBeGreaterThan(0);
    for (const save of saves) {
      expect(save.if).toContain("github.event_name == 'push'");
      expect(save.if).toContain("github.ref == 'refs/heads/main'");
    }

    const restored = ciSteps
      .filter((s) => s.uses?.startsWith('actions/cache/restore@'))
      .map((s) => s.with?.path);
    expect(saves.map((s) => s.with?.path).filter((path) => !restored.includes(path))).toEqual([]);
  });

  it('the aggregate job fails closed when detect did not succeed', () => {
    // Every build lane is gated on detect's output. A detect that is skipped
    // leaves them skipped too: no "failure" to find, and a green required check.
    expect(ci).toContain('DETECT_RESULT: $' + '{{ needs.detect.result }}');
    expect(ci).toContain('if [ "$DETECT_RESULT" != "success" ]; then');
  });

  it('every action is pinned to a commit SHA, in every workflow', () => {
    // A tag is mutable: `@v7` runs whatever that tag points at on the day.
    const unpinned = allSteps
      .map((s) => s.uses)
      .filter((u): u is string => u !== undefined && !/@[0-9a-f]{40}$/.test(u));
    expect(unpinned).toEqual([]);
  });

  it('no checkout leaves the token in the git config', () => {
    const checkouts = allSteps.filter((s) => s.uses?.startsWith('actions/checkout@'));
    expect(checkouts.length).toBeGreaterThan(0);
    expect(checkouts.filter((s) => s.with?.['persist-credentials'] !== false)).toEqual([]);
  });

  it('CI also runs for the merge queue and on demand', () => {
    const triggers = ci.slice(ci.indexOf('\non:\n'), ci.indexOf('\npermissions:\n'));
    for (const trigger of ['pull_request', 'push', 'merge_group', 'workflow_dispatch']) {
      expect(triggers).toMatch(new RegExp(`^ {2}${trigger}:`, 'm'));
    }
  });
});
