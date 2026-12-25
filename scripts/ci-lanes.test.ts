import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from './lib/affected.ts';
import { planCi } from './lib/ci-plan.ts';
import { REPO_ROOT } from './lib/git.ts';
import { VERIFIED_PREFIX } from './lib/verified-tree.ts';

/**
 * How ci.yml carries out the plan `detect` makes, and what one run leaves for the next.
 * scripts/lib/ci-plan.test.ts holds the plan; a lane that is skipped looks like a lane that
 * is green, so the wiring between the two is held here.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const detector = await Bun.file(`${REPO_ROOT}/scripts/changed.ts`).text();

interface Step {
  name?: string;
  uses?: string;
  if?: string;
  run?: string;
  with?: Record<string, unknown>;
}
interface Job {
  needs?: string | string[];
  if?: string;
  outputs?: Record<string, string>;
  steps: Step[];
  strategy?: { matrix: Record<string, unknown> };
}
const ciJobs = (Bun.YAML.parse(ci) as { jobs: Record<string, Job> }).jobs;

describe('the lanes of a CI run', () => {
  it('every lane runs on what `detect` decided, and on nothing the workflow decides again', async () => {
    // scripts/lib/ci-plan.test.ts holds the decision: a PR builds with clang, and the merge
    // queue, main and a manual run add gcc. A lane with a condition of its own would be a
    // second, untested plan.
    const output = (name: string) => `needs.detect.outputs.${name}`;
    const cells = (name: string) => '$' + `{{ fromJSON(${output(name)}) }}`;
    const matrices = Object.entries(ciJobs).flatMap(([id, { strategy }]) =>
      strategy ? [[id, strategy.matrix] as const] : [],
    );
    expect(Object.fromEntries(matrices)).toEqual({
      build: { include: cells('dev') },
      sanitizers: { shard: cells('asan') },
      portability: { include: cells('portability') },
      tidy: { shard: cells('tidy_shards') },
      fill: { cache: cells('fill') },
    });
    const conditions = Object.entries(ciJobs).map(([id, job]) => [id, job.if]);
    expect(Object.fromEntries(conditions)).toEqual({
      detect: undefined,
      guards: undefined,
      build: `${output('dev')} != '[]'`,
      sanitizers: `${output('asan')} != '[]'`,
      release: `${output('build_needed')} == 'true'`,
      portability: `${output('portability')} != '[]'`,
      tidy: `${output('tidy_shards')} != '[]'`,
      fill: `${output('fill')} != '[]'`,
      'tidy-cache': "github.event_name == 'push' && github.ref == 'refs/heads/main'",
      ci: 'always()',
    });
    // The guards take half a minute and the lanes a hundred: none starts over a tree the
    // guards refuse. Not over `build` too: the longest lane would then start minutes later,
    // and ASan, though never red alone in 30 failed runs, is red beside a build it ran with.
    for (const id of ['build', 'sanitizers', 'release', 'portability', 'tidy', 'fill'])
      expect({ id, needs: ciJobs[id]?.needs }).toEqual({ id, needs: ['detect', 'guards'] });
    // Filling main's caches is no verdict on the commit: the required check never waits for it.
    expect(ciJobs.ci?.needs).not.toContain('fill');
    // Each output is one changed.ts or tidy.ts writes: a misspelled one is empty, and reads as
    // "this lane is not needed".
    const outputs = ciJobs.detect?.outputs ?? {};
    const used = [...ci.matchAll(/needs\.detect\.outputs\.(\w+)/g)].map((m) => m[1] ?? '');
    expect([...new Set(used)].filter((name) => !(name in outputs))).toEqual([]);
    const written = (file: string) =>
      [...file.matchAll(/`(?:\w+=.*\\n)?(\w+)=\$\{/g)].map((m) => m[1] ?? '');
    const taken = (step: string) =>
      [
        ...JSON.stringify(ciJobs.detect).matchAll(
          new RegExp(`steps\\.${step}\\.outputs\\.(\\w+)`, 'g'),
        ),
      ].map((m) => m[1] ?? '');
    expect(written(detector).toSorted()).toEqual([...new Set(taken('detect'))].sort());
    const tidy = await Bun.file(`${REPO_ROOT}/scripts/tidy.ts`).text();
    for (const name of taken('tidy')) expect(tidy).toContain(`${name}=$` + '{');
  });

  it('splits the suites as the clang-tidy plan finds the push, and widely when it says nothing', () => {
    const outputs = ciJobs.detect?.outputs ?? {};
    const step = 'steps.detect.outputs.';
    for (const lane of ['dev', 'asan', 'portability'])
      expect(outputs[lane]).toBe(
        '$' +
          `{{ steps.tidy.outputs.reach == 'narrow' && ${step}${lane}_narrow || ${step}${lane} }}`,
      );
  });

  it('a green pull request leaves its proof last, and a red one leaves none', () => {
    const steps = ciJobs.ci?.steps ?? [];
    const proof = steps.at(-1);
    expect(proof?.uses).toStartWith('actions/upload-artifact@');
    // The tree and the base it was tested on: a push reuses the verdict only from the same base,
    // where the pull request's diff, and so its lanes, are the push's (verified-tree.ts).
    const output = (name: string) => '$' + `{{ needs.detect.outputs.${name} }}`;
    expect(proof?.with?.name).toBe(`${VERIFIED_PREFIX}${output('tree')}-${output('base')}`);
    // No status function in the condition: GitHub then adds success(), over every grade above.
    expect(proof?.if).toBe("github.event_name == 'pull_request'");
    const grades = steps.filter((s) => s.name?.startsWith('Grade '));
    expect(grades).toHaveLength(3);
    expect(steps.indexOf(grades.at(-1) as Step)).toBeLessThan(steps.length - 1);
  });

  it('every cache a pull request restores is saved by some lane of a proven push', () => {
    // clang-tidy's was not: main's stayed the one of the last unproven push, five days old, and
    // every pull request linted all 825 files again.
    const push = planCi({
      event: 'push',
      changed: [UNKNOWN_BASE],
      portable: [UNKNOWN_BASE],
      releaseOnly: false,
      proven: true,
      reach: 'narrow',
    });
    const saved: string[] = [];
    for (const { compiler } of push.dev) saved.push(`ccache-dev-${compiler}`);
    for (const cache of push.fill) saved.push(`ccache-${cache}`);
    for (const { suite, runner } of push.portability)
      if (suite === 'whole') saved.push(`${runner} ccache-dev-clang`);
    if (push.tidy === '--all' && ciJobs['tidy-cache']) saved.push('tidy');
    expect(saved.sort()).toEqual([
      'ccache-asan',
      'ccache-dev-clang',
      'ccache-dev-gcc',
      'ccache-release',
      'macos-15 ccache-dev-clang',
      'tidy',
      'windows-2025 ccache-dev-clang',
    ]);
    // The families the jobs restore, by key: no other one.
    const families = [...ci.matchAll(/restore-keys: (\S.*)$/gm)].map(([, key = '']) =>
      key.replaceAll('$' + '{{ runner.os }}-', ''),
    );
    expect([...new Set(families)].sort()).toEqual([
      'ccache-$' + '{{ matrix.cache }}-',
      'ccache-asan-',
      'ccache-dev-$' + '{{ matrix.compiler }}-',
      'ccache-dev-clang-',
      'ccache-release-',
      'tidy-',
    ]);
  });

  it("a pull request's objects reach its next push, and never main's caches", () => {
    const hands = (s: Step) => s.run?.includes('scripts/ci/handover.ts') ?? false;
    const fetches = Object.entries(ciJobs).flatMap(([id, { steps }]) =>
      steps.filter((s) => hands(s)).map((s) => ({ id, run: s.run ?? '', if: s.if })),
    );
    expect(fetches.length).toBeGreaterThan(0);
    // Pull requests only, objects and verdicts alike: handover.ts refuses any other event, and
    // the step must not ask it to.
    const offPulls = fetches.filter(
      (s) =>
        s.run.includes('handover.ts fetch') &&
        !s.if?.includes("github.event_name == 'pull_request'"),
    );
    expect(offPulls).toEqual([]);
    // Given after red tests too, and not when nothing was fetched before it.
    const packs = fetches.filter((s) => s.run.includes('handover.ts pack'));
    const lanes = ['build', 'sanitizers', 'release', 'portability', 'tidy', 'tidy'];
    expect(packs.map(({ id }) => id)).toEqual(lanes);
    const given = "!cancelled() && github.event_name == 'pull_request'";
    for (const pack of packs.slice(0, 3)) expect(pack.if).toBe('$' + `{{ ${given} }}`);
    expect(packs[3]?.if).toBe('$' + `{{ ${given} && matrix.suite != 'none' }}`);
    // Six shards, one donor: the first carries its verdicts on, the rest only their own.
    const shards = packs.slice(4).map(({ run, if: when }) => [when, run]);
    const tidyPack =
      'bun run scripts/ci/handover.ts pack build/dev/tidy-cache "$RUNNER_TEMP/handover"';
    expect(shards).toEqual([
      ['$' + `{{ ${given} && strategy.job-index == 0 }}`, `${tidyPack} --keep`],
      ['$' + `{{ ${given} && strategy.job-index != 0 }}`, `${tidyPack} --keep --own`],
    ]);
    // Main's caches take nothing a pull request made, through the proof either.
    expect(detector).toContain('const earlier = await donors(event);');
    expect(detector).toContain('donor_runs=$' + '{JSON.stringify(earlier.map(({ id }) => id))}');
  });
});
