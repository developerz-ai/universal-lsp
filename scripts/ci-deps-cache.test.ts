import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/**
 * How CI jobs use the third-party dependency cache. Split from ci-parity.test.ts
 * (one file, one job): every pinned archive is fetched at configure time into
 * CPM_SOURCE_CACHE, so a job that configures without it re-downloads them all.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();

interface Step {
  name?: string;
  uses?: string;
  run?: string;
  with?: Record<string, unknown>;
}
interface Job {
  'runs-on'?: string;
  steps: Step[];
}
interface Workflow {
  env?: Record<string, string>;
  jobs: Record<string, Job>;
}
const ciSteps = Object.values((Bun.YAML.parse(ci) as Workflow).jobs).flatMap((job) => job.steps);

const CPM_PATH = '$' + '{{ env.CPM_SOURCE_CACHE }}';

/**
 * What is wrong with how `jobs` use the third-party dependency cache
 * (cmake/ThirdParty.cmake fetches every pinned archive at configure time into
 * CPM_SOURCE_CACHE). Reads the parsed steps, not the text: a rule matched by
 * regex is passed by any step spelled a little differently.
 */
function dependencyCacheProblems(
  env: Record<string, string> | undefined,
  jobs: Record<string, Job>,
): string[] {
  const problems: string[] = [];
  if (!env?.CPM_SOURCE_CACHE) problems.push('no workflow-level CPM_SOURCE_CACHE');
  for (const [job, { steps }] of Object.entries(jobs)) {
    // A job that configures without the cache re-downloads every archive on every
    // run, and so does one that restores it after the step that needed it.
    const consumer = steps.findIndex((s) =>
      /cmake --preset|native-build\.ts|bin\/check|bin\/dev (deps|build|test|tsan|asan|bench|fuzz)/.test(
        s.run ?? '',
      ),
    );
    if (consumer < 0) continue;
    const restore = steps.findIndex(
      (s) => s.uses?.startsWith('actions/cache/restore@') && s.with?.path === CPM_PATH,
    );
    if (restore < 0) {
      problems.push(`${job}: configures without restoring the dependency cache`);
      continue;
    }
    if (restore > consumer) {
      problems.push(`${job}: restores the dependency cache after the step that configures`);
    }
    const inputs = steps[restore]?.with ?? {};
    // A key that ignores the manifest serves a cache from before a re-pin.
    if (!String(inputs.key ?? '').includes("hashFiles('third_party/manifest.json'")) {
      problems.push(`${job}: the cache key does not hash third_party/manifest.json`);
    }
    // A prefix restore brings back the previous pins' sources, and the save then
    // stores both: every re-pin grows the entry every later job downloads.
    if ('restore-keys' in inputs) {
      problems.push(`${job}: restore-keys carries superseded pins into the next save`);
    }
  }
  return problems;
}

/** One job around `steps`, for the rule's own tests. */
const jobWith = (...steps: Step[]): Record<string, Job> => ({ build: { steps } });
const CPM_ENV = { CPM_SOURCE_CACHE: '~/.cache/CPM' };
const RESTORE: Step = {
  uses: 'actions/cache/restore@v6',
  with: { path: CPM_PATH, key: 'cpm-$' + "{{ hashFiles('third_party/manifest.json') }}" },
};
const CONFIGURE: Step = { name: 'Configure', run: 'cmake --preset dev' };

describe('CI dependency cache', () => {
  it('every job that configures restores the dependency cache first, by exact key', async () => {
    const workflow = Bun.YAML.parse(ci) as Workflow;
    expect(dependencyCacheProblems(workflow.env, workflow.jobs)).toEqual([]);
    // release.yml: its two jobs that ship nothing. What it ships downloads (release-parity.test.ts).
    const { env: tagEnv, jobs: tagJobs } = Bun.YAML.parse(release) as Workflow;
    const free = Object.entries(tagJobs).filter(([id]) =>
      ['macos', 'graph-lite-deep'].includes(id),
    );
    expect(free).toHaveLength(2);
    expect(dependencyCacheProblems(tagEnv, Object.fromEntries(free))).toEqual([]);
    // Every other workflow's Linux jobs: 63 downloads each, and one GitHub 504 among
    // them failed a Micro run.
    for (const file of ['deep.yml', 'micro.yml', 'perf.yml', 'rust-truth.yml']) {
      const { env, jobs } = Bun.YAML.parse(
        await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text(),
      ) as Workflow;
      const linux = Object.entries(jobs).filter(([, job]) =>
        job['runs-on']?.startsWith('ubuntu-latest'),
      );
      expect(linux.length).toBeGreaterThan(0);
      expect({ file, problems: dependencyCacheProblems(env, Object.fromEntries(linux)) }).toEqual({
        file,
        problems: [],
      });
    }
    // Somebody has to write it, and only from main (the rule above).
    const save = ciSteps.find(
      (s) => s.uses?.startsWith('actions/cache/save@') && s.with?.path === CPM_PATH,
    );
    expect(save).toBeDefined();
  });

  describe('the dependency cache rule', () => {
    it('accepts a restore before the configure', () => {
      expect(dependencyCacheProblems(CPM_ENV, jobWith(RESTORE, CONFIGURE))).toEqual([]);
    });

    it('rejects a workflow with no CPM_SOURCE_CACHE', () => {
      expect(dependencyCacheProblems({}, jobWith(RESTORE, CONFIGURE))).toEqual([
        'no workflow-level CPM_SOURCE_CACHE',
      ]);
    });

    it('rejects a job that configures with no restore', () => {
      expect(dependencyCacheProblems(CPM_ENV, jobWith(CONFIGURE))).toEqual([
        'build: configures without restoring the dependency cache',
      ]);
    });

    it('rejects a restore placed after the configure step', () => {
      expect(dependencyCacheProblems(CPM_ENV, jobWith(CONFIGURE, RESTORE))).toEqual([
        'build: restores the dependency cache after the step that configures',
      ]);
    });

    it('rejects restore-keys, which would carry superseded pins into the next save', () => {
      const prefix = { ...RESTORE, with: { ...RESTORE.with, 'restore-keys': 'cpm-' } };
      expect(dependencyCacheProblems(CPM_ENV, jobWith(prefix, CONFIGURE))).toEqual([
        'build: restore-keys carries superseded pins into the next save',
      ]);
    });

    it('rejects a key that ignores the manifest', () => {
      const stale = { ...RESTORE, with: { ...RESTORE.with, key: 'cpm-linux' } };
      expect(dependencyCacheProblems(CPM_ENV, jobWith(stale, CONFIGURE))).toEqual([
        'build: the cache key does not hash third_party/manifest.json',
      ]);
    });
  });
});
