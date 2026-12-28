import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/**
 * What holds a release back. release.yml builds beside CI's verdict and not after it, so two
 * jobs carry all of it: `tag`, in front of whatever costs a machine, and `sign`, in front of
 * whatever signs, writes or publishes. scripts/release-parity.test.ts holds the rest of its shape.
 */
interface Job {
  needs?: string | string[];
  if?: string;
  permissions?: Record<string, string>;
  steps?: Array<{ uses?: string; run?: string; env?: Record<string, string> }>;
}
const text = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();
const release = (Bun.YAML.parse(text) as { jobs: Record<string, Job> }).jobs;
const needsOf = (job: Job | undefined) => [job?.needs ?? []].flat();

/** Every job that `id` waits for, and what those wait for. */
const before = (id: string): Set<string> =>
  new Set(needsOf(release[id]).flatMap((need) => [need, ...before(need)]));

const RESULTS = ['success', 'failure', 'cancelled', 'skipped'];
/** Every way in which `jobs` can have ended. */
const outcomesOf = (jobs: readonly string[]) =>
  jobs.reduce<Array<Record<string, string>>>(
    (all, id) => all.flatMap((one) => RESULTS.map((result) => ({ ...one, [id]: result }))),
    [{}],
  );

/** What GitHub makes of a job's `if` at `tag`: the operators and functions release.yml uses. */
function holds(
  condition: string | undefined,
  tag: string,
  results: Record<string, string>,
  cancelled: boolean,
): boolean {
  const js = (condition ?? '')
    .replace(/^\$\{\{|\}\}$/g, '')
    .replace(/needs\.([\w-]+)\.result/g, (_, id) => JSON.stringify(results[id]))
    .replaceAll('github.ref_name', JSON.stringify(tag))
    .replaceAll(' == ', ' === ');
  const functions = {
    cancelled: () => cancelled,
    contains: (text: string, part: string) => text.includes(part),
    startsWith: (text: string, start: string) => text.startsWith(start),
  };
  return new Function(...Object.keys(functions), `return (${js});`)(...Object.values(functions));
}

describe('release.yml', () => {
  it('signs only when all that a tag of its kind asks for is green', () => {
    // The builds run beside `verify`, so this one condition is what holds a release back: every
    // result each job can have, against the one set that may pass. A job that ran out of time is
    // `cancelled`, and one whose own `needs` failed is `skipped`.
    const asked = { v: ['verify', 'build', 'macos'], 'graph-lite-v': ['verify', 'graph-lite'] };
    const jobs = needsOf(release.sign);
    expect(jobs.toSorted()).toEqual([...new Set(Object.values(asked).flat())].sort());
    const outcomes = outcomesOf(jobs);
    for (const [kind, needed] of Object.entries(asked))
      for (const cancelled of [false, true]) {
        const signed = outcomes.filter((results) =>
          holds(release.sign?.if, `${kind}1.2.3`, results, cancelled),
        );
        const right = outcomes.filter(
          (results) => !cancelled && needed.every((id) => results[id] === 'success'),
        );
        expect({ kind, cancelled, signed }).toEqual({ kind, cancelled, signed: right });
      }
    // Every tag that reaches it is one of the two kinds.
    expect(outcomes.filter((results) => holds(release.sign?.if, 'main', results, false))).toEqual(
      [],
    );
  });

  it('what writes, signs or publishes comes after `sign`, and only when that is green', () => {
    const writes = Object.entries(release)
      .filter(
        ([, job]) =>
          Object.values(job.permissions ?? {}).includes('write') ||
          JSON.stringify(job).includes('secrets.'),
      )
      .map(([id]) => id);
    expect(writes).toEqual(['sign', 'publish', 'npm', 'homebrew', 'image']);
    for (const id of writes)
      expect({ id, after: id === 'sign' || before(id).has('sign') }).toEqual({ id, after: true });
    // Their `!cancelled()` takes GitHub's own "all of `needs` are green" away: they say it again.
    for (const id of writes.slice(1)) {
      const ran = outcomesOf(needsOf(release[id])).filter((results) =>
        holds(release[id]?.if, 'v1.2.3', results, false),
      );
      const green = Object.fromEntries(needsOf(release[id]).map((need) => [need, 'success']));
      expect({ id, ran }).toEqual({ id, ran: [green] });
    }
  });

  it('a dispatch from anything but a release tag is refused before checkout', () => {
    const [guard, checkout] = release.tag?.steps ?? [];
    expect(checkout?.uses).toStartWith('actions/checkout@');
    // The builds no longer wait for CI's verdict, so this is the one thing in front of what costs.
    expect(release.tag?.if).toBeUndefined();
    expect(needsOf(release.tag)).toEqual([]);
    const free = Object.keys(release).filter((id) => id !== 'tag' && !before(id).has('tag'));
    expect(free).toEqual([]);
    for (const id of ['verify', 'build', 'macos', 'graph-lite'])
      expect({ id, needs: release[id]?.needs }).toEqual({ id, needs: 'tag' });
    expect(guard?.run).toContain('refs/tags/v[0-9]* | refs/tags/graph-lite-v[0-9]*) ;;');
    expect(guard?.run).toContain(`"refs/tags/\${TAG}" != "$REF"`);
    expect(guard?.env).toEqual({
      REF: '$' + '{{ github.ref }}',
      TAG: '$' + '{{ inputs.tag }}',
    });
  });
});
