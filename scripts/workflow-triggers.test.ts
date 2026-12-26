import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/**
 * What may start a workflow, and how long it keeps what it made. A clock may start none: a
 * scheduled run spends its minutes whether or not anything changed, and a red one is read by
 * nobody. What needs a slow run has a place that a person or a change starts: `bin/check --deep` before a release (scripts/lib/deep.ts),
 * a pull request's paths, or the release itself.
 */
const dir = `${REPO_ROOT}/.github/workflows`;
const files = [...new Bun.Glob('*.{yml,yaml}').scanSync(dir)].sort();
interface Step {
  uses?: string;
  with?: Record<string, unknown>;
}
const workflows = await Promise.all(
  files.map(async (file) => {
    const { on, concurrency, jobs } = Bun.YAML.parse(await Bun.file(`${dir}/${file}`).text()) as {
      on: string | string[] | Record<string, unknown>;
      concurrency?: { group: string; 'cancel-in-progress': boolean | string };
      jobs: Record<string, { steps?: Step[] }>;
    };
    return { file, on, concurrency, steps: Object.values(jobs).flatMap((job) => job.steps ?? []) };
  }),
);

/** The events of an `on:`, in each of the three shapes GitHub reads. */
export const eventsOf = (on: string | string[] | Record<string, unknown>): string[] =>
  typeof on === 'string' ? [on] : Array.isArray(on) ? on : Object.keys(on);

/**
 * Does a `cancel-in-progress` cancel a pull request's superseded run? Literal `true`, or an
 * expression reviewed to be true on every pull request. Any other string is not enough:
 * `${{ false }}` is a nonempty string too, and GitHub leaves the old run going.
 */
const CANCELS_ON_PULLS: Record<string, string> = {
  // A pull request's ref is refs/pull/<n>/merge.
  ['$' + "{{ github.ref != 'refs/heads/main' }}"]: 'ci.yml',
  // Called at a tag it is part of a release, which nothing cancels.
  ['$' + "{{ github.event_name == 'pull_request' }}"]: 'release-build.yml',
};
const cancelsOnPulls = (value: boolean | string | undefined): boolean =>
  value === true || (typeof value === 'string' && value in CANCELS_ON_PULLS);

/** Every file a release PR writes (release-please-config.json), of either product. */
async function releaseFiles(): Promise<string[]> {
  const { packages } = (await Bun.file(`${REPO_ROOT}/release-please-config.json`).json()) as {
    packages: Record<string, { 'extra-files': string[] }>;
  };
  const written = Object.entries(packages).flatMap(([product, { 'extra-files': files }]) =>
    ['CHANGELOG.md', ...files].map((file) => (product === '.' ? file : `${product}/${file}`)),
  );
  return ['.release-please-manifest.json', ...written];
}

/** Does a pull request that changes `files` start a workflow with this `on:`? */
function startedBy(on: string | string[] | Record<string, unknown>, files: string[]): boolean {
  if (!eventsOf(on).includes('pull_request')) return false;
  const filter = typeof on === 'object' && !Array.isArray(on) ? on.pull_request : null;
  const { paths } = (filter ?? {}) as { paths?: string[] };
  return !paths || paths.some((path) => files.some((file) => new Bun.Glob(path).match(file)));
}

describe('workflow triggers', () => {
  it('reads every shape of `on:`', () => {
    for (const yaml of ['on: schedule', 'on: [push, schedule]', "on: {schedule: [{cron: '* *'}]}"])
      expect(eventsOf((Bun.YAML.parse(yaml) as { on: string }).on)).toContain('schedule');
  });

  it('no workflow runs on a schedule', () => {
    expect(files).toContain('ci.yml');
    const scheduled = workflows.filter(({ on }) => eventsOf(on).includes('schedule'));
    expect(scheduled.map(({ file }) => file)).toEqual([]);
  });

  it('two merges within a minute each get a whole CI run on main', () => {
    // One group for main would cancel the older run, or drop it from the queue: its gcc and
    // Windows verdicts would be nobody's, and the release that ships it waits for them.
    const main = workflows.find(({ file }) => file === 'ci.yml')?.concurrency;
    expect(main?.group).toContain("github.ref == 'refs/heads/main' && github.sha ||");
    expect(main?.['cancel-in-progress']).toContain("github.ref != 'refs/heads/main'");
  });

  // GITHUB_TOKEN opens a release PR, so GitHub holds each of its runs until one is approved, and
  // release-please.yml approves those it expects. Micro was no such one: its `paths` named the
  // CMakeLists.txt that a release bumped, and every release PR kept a red run with no job in it.
  it('a release PR starts only the runs that release-please.yml approves', async () => {
    const release = await Bun.file(`${dir}/release-please.yml`).text();
    const expected = /^ +expected='([^']+)'$/m.exec(release)?.[1]?.split(' ') ?? [];
    expect(expected).toContain('ci.yml');
    const bumped = await releaseFiles();
    expect(bumped).toContain('engine/include/engine/version.h');
    const started = workflows.filter(({ on }) => startedBy(on, bumped)).map(({ file }) => file);
    expect(started.sort()).toEqual(expected.sort());

    expect(startedBy({ pull_request: { paths: ['engine/**'] } }, bumped)).toBe(true);
    expect(startedBy({ pull_request: { paths: ['cmake/**'] } }, bumped)).toBe(false);
    expect(startedBy(['pull_request'], bumped)).toBe(true);
    expect(startedBy({ push: null }, bumped)).toBe(false);
  });

  it('a newer push to a pull request cancels the run it supersedes, in every workflow', () => {
    const onPulls = workflows.filter(({ on }) => eventsOf(on).includes('pull_request'));
    expect(onPulls.length).toBeGreaterThan(0);
    for (const { file, concurrency } of onPulls) {
      const group = concurrency?.group ?? '';
      const perPull = /github\.ref\b|github\.event\.pull_request\.number/.test(group);
      expect({ file, perPull }).toEqual({ file, perPull: true });
      expect({ file, cancels: cancelsOnPulls(concurrency?.['cancel-in-progress']) }).toEqual({
        file,
        cancels: true,
      });
    }
  });

  it('reads only literal true, or a reviewed expression, as cancelling', () => {
    for (const no of [
      '$' + '{{ false }}',
      'false',
      '$' + "{{ github.ref == 'refs/heads/main' }}",
      false,
    ])
      expect({ no, cancels: cancelsOnPulls(no) }).toEqual({ no, cancels: false });
    expect(cancelsOnPulls(true)).toBe(true);
  });

  it('keeps no artifact longer than somebody can use it', () => {
    // GitHub's default is 90 days. A run can be run again, and so needs its files, for 30.
    const kept = workflows.flatMap(({ file, steps }) =>
      steps
        .filter((step) => step.uses?.startsWith('actions/upload-artifact@'))
        .map((step) => ({ file, name: step.with?.name, days: step.with?.['retention-days'] })),
    );
    expect(kept.length).toBeGreaterThan(0);
    expect(kept.filter(({ days }) => days === undefined)).toEqual([]);
    // The bench's reports: the trend reads those of earlier releases, weeks apart.
    const long = kept.filter(({ days }) => typeof days === 'number' && days > 30);
    expect(long).toEqual([{ file: 'perf.yml', name: 'perf', days: 90 }]);
  });
});
