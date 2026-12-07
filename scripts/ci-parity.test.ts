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
  name?: string;
  if?: string;
  uses?: string;
  run?: string;
  with?: Record<string, string>;
}
interface Workflow {
  env?: Record<string, string>;
  jobs: Record<string, { steps: Step[] }>;
}

const MAIN_ONLY = "github.ref == 'refs/heads/main'";

/**
 * What is wrong with a workflow's use of the third-party dependency cache
 * (cmake/ThirdParty.cmake fetches at configure time into CPM_SOURCE_CACHE).
 * Reads the parsed steps, not the text: a rule matched by regex is passed by any
 * step spelled a little differently.
 */
function dependencyCacheProblems(workflow: string): string[] {
  const { env, jobs } = Bun.YAML.parse(workflow) as Workflow;
  const problems: string[] = [];
  if (!env?.CPM_SOURCE_CACHE) problems.push('no workflow-level CPM_SOURCE_CACHE');

  for (const [job, { steps }] of Object.entries(jobs)) {
    for (const step of steps) {
      const uses = step.uses ?? '';
      // A PR must never write the cache main reads: no read-write actions/cache,
      // and every save is an `&&` conjunct away from any other ref.
      if (uses.startsWith('actions/cache@')) {
        problems.push(`${job}: read-write actions/cache — use cache/restore + cache/save`);
      }
      const condition = String(step.if ?? '');
      const mainOnly =
        !condition.includes('||') &&
        condition
          .split('&&')
          .map((c) => c.trim())
          .includes(MAIN_ONLY);
      if (uses.startsWith('actions/cache/save@') && !mainOnly) {
        problems.push(`${job}: a cache save without a main-only \`if\``);
      }
    }

    // A job that configures without the cache re-downloads every archive on every
    // run — and so does one that restores it after the step that needed it.
    const consumer = steps.findIndex((s) => /cmake --preset|bin\/check/.test(s.run ?? ''));
    if (consumer < 0) continue;
    const restore = steps.findIndex((s) => s.uses?.startsWith('actions/cache/restore@'));
    if (restore < 0) {
      problems.push(`${job}: configures without restoring the dependency cache`);
      continue;
    }
    if (restore > consumer) {
      problems.push(`${job}: restores the dependency cache after the step that configures`);
    }
    const inputs = steps[restore]?.with ?? {};
    // A key that ignores the manifest serves a cache from before a re-pin.
    if (!inputs.key?.includes("hashFiles('third_party/manifest.json'")) {
      problems.push(`${job}: the cache key does not hash third_party/manifest.json`);
    }
    if (!/^\$\{\{ env\.CPM_SOURCE_CACHE \}\}$/.test(inputs.path ?? '')) {
      problems.push(`${job}: the cache path is not env.CPM_SOURCE_CACHE`);
    }
    // A prefix restore brings back the previous pins' sources, and the save then
    // stores both: every re-pin grows the cache every later job downloads.
    if ('restore-keys' in inputs) {
      problems.push(`${job}: restore-keys carries superseded pins into the next save`);
    }
  }
  return problems;
}

/** A one-job workflow around `steps`, for the rule's own tests. */
function workflowWith(steps: string): string {
  return `env:
  CPM_SOURCE_CACHE: ~/.cache/CPM
jobs:
  build:
    steps:
${steps}`;
}

const RESTORE = `      - id: deps
        uses: actions/cache/restore@v6
        with:
          path: \${{ env.CPM_SOURCE_CACHE }}
          key: cpm-\${{ hashFiles('third_party/manifest.json') }}
`;
const CONFIGURE = `      - name: Configure
        run: cmake --preset dev
`;
const SAVE = `      - name: Save the dependency cache
        if: github.ref == 'refs/heads/main' && steps.deps.outputs.cache-hit != 'true'
        uses: actions/cache/save@v6
`;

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

  it('both workflows restore the dependency cache before configuring and save it from main only', () => {
    expect(dependencyCacheProblems(ci)).toEqual([]);
    expect(dependencyCacheProblems(release)).toEqual([]);
    expect(ci).toContain('actions/cache/save@'); // somebody has to write it
  });

  describe('the dependency cache rule', () => {
    it('accepts restore, configure, main-only save', () => {
      expect(dependencyCacheProblems(workflowWith(RESTORE + CONFIGURE + SAVE))).toEqual([]);
    });

    it('rejects a job that configures with no restore', () => {
      expect(dependencyCacheProblems(workflowWith(CONFIGURE))).toEqual([
        'build: configures without restoring the dependency cache',
      ]);
    });

    it('rejects a restore placed after the configure step', () => {
      expect(dependencyCacheProblems(workflowWith(CONFIGURE + RESTORE))).toEqual([
        'build: restores the dependency cache after the step that configures',
      ]);
    });

    it('rejects a second, unguarded save beside the guarded one', () => {
      const unguarded = `      - name: Save again
        uses: actions/cache/save@v6
`;
      expect(dependencyCacheProblems(workflowWith(RESTORE + CONFIGURE + SAVE + unguarded))).toEqual(
        ['build: a cache save without a main-only `if`'],
      );
    });

    it('rejects a save whose condition also admits another ref', () => {
      const widened = SAVE.replace("!= 'true'", "!= 'true' || github.event_name == 'pull_request'");
      expect(dependencyCacheProblems(workflowWith(RESTORE + CONFIGURE + widened))).toEqual([
        'build: a cache save without a main-only `if`',
      ]);
    });

    it('rejects the read-write actions/cache', () => {
      const readWrite = RESTORE.replace('actions/cache/restore@', 'actions/cache@');
      expect(dependencyCacheProblems(workflowWith(readWrite + CONFIGURE))).toContain(
        'build: read-write actions/cache — use cache/restore + cache/save',
      );
    });

    it('rejects restore-keys, which would carry superseded pins into the next save', () => {
      const prefix = `${RESTORE}          restore-keys: cpm-\n`;
      expect(dependencyCacheProblems(workflowWith(prefix + CONFIGURE))).toEqual([
        'build: restore-keys carries superseded pins into the next save',
      ]);
    });

    it('rejects a key that ignores the manifest', () => {
      const stale = RESTORE.replace("hashFiles('third_party/manifest.json')", 'runner.os');
      expect(dependencyCacheProblems(workflowWith(stale + CONFIGURE))).toEqual([
        'build: the cache key does not hash third_party/manifest.json',
      ]);
    });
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
