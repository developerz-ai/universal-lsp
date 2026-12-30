import { describe, expect, it } from 'bun:test';

import { WINDOWS_SOURCE } from './lib/affected.ts';
import { commandsOf } from './lib/cmake-read.ts';
import { unreadable } from './lib/ctest-regex.ts';
import { FUZZ_SECONDS } from './lib/deep.ts';
import { REPO_ROOT } from './lib/git.ts';
import { holds } from './lib/workflow-if.ts';
import { DEEP_CHECK, RUST_TRUTH_CHECK } from './release/ci-passed.ts';

/**
 * What holds a release back. release.yml builds beside CI's verdict and not after it, so two
 * jobs carry all of it: `tag`, in front of whatever costs a machine, and `sign`, in front of
 * whatever signs, writes or publishes. scripts/release-parity.test.ts holds the rest of its shape.
 */
interface Job {
  name?: string;
  needs?: string | string[];
  if?: string;
  'timeout-minutes'?: number;
  permissions?: Record<string, string>;
  steps?: Array<{ if?: string; uses?: string; run?: string; env?: Record<string, string> }>;
}
const jobsOf = async (file: string) => {
  const text = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
  return (Bun.YAML.parse(text) as { jobs: Record<string, Job> }).jobs;
};
const release = await jobsOf('release.yml');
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

/** Whether `id` runs at `tag` when the jobs it needs ended so. */
const runs = (id: string, tag: string, results: Record<string, string>, cancelled = false) =>
  holds(
    release[id]?.if,
    {
      github: { ref_name: tag },
      needs: Object.fromEntries(Object.entries(results).map(([job, result]) => [job, { result }])),
    },
    cancelled,
  );

describe('release.yml', () => {
  it('signs only when all that a tag of its kind asks for is green', () => {
    // The builds run beside `verify`, so this one condition is what holds a release back: every
    // result each job can have, against the one set that may pass. A job that ran out of time is
    // `cancelled`, and one whose own `needs` failed is `skipped`.
    const asked = {
      v: ['verify', 'build', 'macos'],
      'graph-lite-v': ['verify', 'graph-lite', 'graph-lite-deep'],
    };
    const jobs = needsOf(release.sign);
    expect(jobs.toSorted()).toEqual([...new Set(Object.values(asked).flat())].sort());
    const outcomes = outcomesOf(jobs);
    for (const [kind, needed] of Object.entries(asked))
      for (const cancelled of [false, true]) {
        const signed = outcomes.filter((results) =>
          runs('sign', `${kind}1.2.3`, results, cancelled),
        );
        const right = outcomes.filter(
          (results) => !cancelled && needed.every((id) => results[id] === 'success'),
        );
        expect({ kind, cancelled, signed }).toEqual({ kind, cancelled, signed: right });
      }
    // Every tag that reaches it is one of the two kinds.
    expect(outcomes.filter((results) => runs('sign', 'main', results))).toEqual([]);
  });

  it('`verify` waits for CI, and at an engine tag for the Rust ground truth and the deep checks', async () => {
    const waits = (release.verify?.steps ?? []).filter((step) =>
      step.run?.includes('ci-passed.ts'),
    );
    const asked = waits.map((step) => [step.if, step.run?.replace(/ --timeout-min \d+$/, '')]);
    expect(asked).toEqual([
      [undefined, 'bun run scripts/release/ci-passed.ts --sha "$SHA"'],
      ...[RUST_TRUTH_CHECK, DEEP_CHECK].map((check) => [
        "startsWith(github.ref_name, 'v')",
        `bun run scripts/release/ci-passed.ts --sha "$SHA" --check '${check}'`,
      ]),
    ]);
    // By these names, which are those of jobs: one that nobody has would be waited for in vain.
    for (const [file, check] of [
      ['rust-truth.yml', RUST_TRUTH_CHECK],
      ['deep.yml', DEEP_CHECK],
    ] as const)
      expect(Object.values(await jobsOf(file)).map(({ name }) => name)).toContain(check);
    // Each wait names what never came. A job that runs out of time first says nothing.
    const minutes = waits.map((step) => Number(/ --timeout-min (\d+)$/.exec(step.run ?? '')?.[1]));
    const all = minutes.reduce((sum, each) => sum + each, 0);
    expect(release.verify?.['timeout-minutes']).toBeGreaterThan(all);
  });

  it('a graph-lite tag waits for its fuzzers, and for the thread check of each suite with threads', async () => {
    const { steps = [], if: when, permissions } = release['graph-lite-deep'] ?? {};
    expect(when).toBe(release['graph-lite']?.if as string);
    expect(permissions).toBeUndefined();
    const ran = steps.flatMap((step) => (step.run?.startsWith('bin/dev') ? [step.run] : []));
    expect(ran).toEqual([
      expect.stringMatching(/^bin\/dev tsan '[^']+'$/),
      `bin/dev fuzz graph-lite ${FUZZ_SECONDS}`,
    ]);
    const regex = /'([^']+)'/.exec(ran[0] ?? '')?.[1] ?? '';
    expect(unreadable(regex)).toBeUndefined();
    // By what they do. The label is what the deep check before a release selects them by, and two
    // that start threads never had it.
    const dir = 'tests/graph-lite';
    const commands = commandsOf(await Bun.file(`${REPO_ROOT}/${dir}/CMakeLists.txt`).text());
    const suites = commands.flatMap(({ name, args }) =>
      name === 'ulsp_add_test' ? [args.flat()] : [],
    );
    expect(suites.length).toBeGreaterThan(20);
    const threads: string[] = [];
    for (const [suite = '', ...words] of suites) {
      const sources = words.filter((word) => /^\w+\.cpp$/.test(word));
      const texts = await Promise.all(
        sources.map((source) => Bun.file(`${REPO_ROOT}/${dir}/${source}`).text()),
      );
      if (!WINDOWS_SOURCE.test(suite) && /\bstd::j?thread\b/.test(texts.join('\n')))
        threads.push(suite);
    }
    const checked = suites.filter(([suite]) => new RegExp(regex).test(`${suite}.Some.Test`));
    expect(checked.map(([suite]) => suite)).toEqual(threads);
    const labelled = suites.filter((words) => words[words.indexOf('LABELS') + 1] === 'concurrency');
    expect(labelled.map(([suite]) => suite)).toEqual(threads);
  });

  it('what writes, signs or publishes comes after `sign`, and only when that is green', () => {
    const writes = Object.entries(release)
      .filter(
        ([, job]) =>
          Object.values(job.permissions ?? {}).includes('write') ||
          JSON.stringify(job).includes('secrets.'),
      )
      .map(([id]) => id);
    expect(writes).toEqual(['sign', 'publish', 'npm', 'mcp-registry', 'image']);
    for (const id of writes)
      expect({ id, after: id === 'sign' || before(id).has('sign') }).toEqual({ id, after: true });
    // Their `!cancelled()` takes GitHub's own "all of `needs` are green" away: they say it again.
    for (const id of writes.slice(1)) {
      const ran = outcomesOf(needsOf(release[id])).filter((results) => runs(id, 'v1.2.3', results));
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
    for (const id of ['verify', 'build', 'macos', 'graph-lite', 'graph-lite-deep'])
      expect({ id, needs: release[id]?.needs }).toEqual({ id, needs: 'tag' });
    expect(guard?.run).toContain('refs/tags/v[0-9]* | refs/tags/graph-lite-v[0-9]*) ;;');
    expect(guard?.run).toContain(`"refs/tags/\${TAG}" != "$REF"`);
    expect(guard?.env).toEqual({
      REF: '$' + '{{ github.ref }}',
      TAG: '$' + '{{ inputs.tag }}',
    });
  });
});
