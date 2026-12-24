import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/**
 * What may start a workflow. A clock may not: a scheduled run spends its minutes whether or
 * not anything changed, and a red one is read by nobody. What needs a slow run has a place
 * that a person or a change starts: `bin/check --deep` before a release (scripts/lib/deep.ts),
 * a pull request's paths, or the release itself.
 */
const dir = `${REPO_ROOT}/.github/workflows`;
const files = [...new Bun.Glob('*.{yml,yaml}').scanSync(dir)].sort();
const workflows = await Promise.all(
  files.map(async (file) => {
    const { on, concurrency } = Bun.YAML.parse(await Bun.file(`${dir}/${file}`).text()) as {
      on: string | string[] | Record<string, unknown>;
      concurrency?: { group: string; 'cancel-in-progress': boolean | string };
    };
    return { file, on, concurrency };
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
});
