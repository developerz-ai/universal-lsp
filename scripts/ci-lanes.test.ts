import { describe, expect, it } from 'bun:test';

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
  it('every lane runs on what `detect` decided, and on nothing the workflow decides again', () => {
    // scripts/lib/ci-plan.test.ts holds the decision: a PR builds with clang, and the merge
    // queue, main and a manual run add gcc. A lane with a condition of its own would be a
    // second, untested plan.
    const output = (name: string) => `needs.detect.outputs.${name}`;
    expect(ciJobs.build?.strategy?.matrix.compiler).toBe(
      '$' + `{{ fromJSON(${output('compilers')}) }}`,
    );
    const conditions = Object.entries(ciJobs).map(([id, job]) => [id, job.if]);
    expect(Object.fromEntries(conditions)).toEqual({
      detect: undefined,
      guards: undefined,
      build: `${output('compilers')} != '[]'`,
      sanitizers: `${output('build_needed')} == 'true'`,
      release: `${output('build_needed')} == 'true'`,
      portability: `${output('portability_runners')} != '[]'`,
      tidy: `${output('tidy_shards')} != '[]'`,
      fill: `${output('fill')} == 'true'`,
      ci: 'always()',
    });
    // The guards take half a minute and the lanes a hundred: none starts over a tree the
    // guards refuse. Not over `build` too: the longest lane would then start minutes later,
    // and ASan, though never red alone in 30 failed runs, is red beside a build it ran with.
    for (const id of ['build', 'sanitizers', 'release', 'portability', 'tidy'])
      expect({ id, needs: ciJobs[id]?.needs }).toEqual({ id, needs: ['detect', 'guards'] });
    // Each output is one changed.ts or tidy.ts writes: a misspelled one is empty, and reads as
    // "this lane is not needed".
    const outputs = ciJobs.detect?.outputs ?? {};
    const used = [...ci.matchAll(/needs\.detect\.outputs\.(\w+)/g)].map((m) => m[1] ?? '');
    expect([...new Set(used)].filter((name) => !(name in outputs))).toEqual([]);
    const written = (file: string) =>
      [...file.matchAll(/`(?:\w+=.*\\n)?(\w+)=\$\{/g)].map((m) => m[1] ?? '');
    expect(written(detector)).toEqual(
      Object.entries(outputs)
        .filter(([, from]) => from.includes('steps.detect.'))
        .map(([name]) => name)
        .toSorted((a, b) => written(detector).indexOf(a) - written(detector).indexOf(b))
        .concat('tidy_scope')
        .toSorted((a, b) => written(detector).indexOf(a) - written(detector).indexOf(b)),
    );
  });

  it('a green pull request leaves its proof last, and a red one leaves none', () => {
    const steps = ciJobs.ci?.steps ?? [];
    const proof = steps.at(-1);
    expect(proof?.uses).toStartWith('actions/upload-artifact@');
    expect(proof?.with?.name).toBe(`${VERIFIED_PREFIX}$` + '{{ needs.detect.outputs.tree }}');
    // No status function in the condition: GitHub then adds success(), over every grade above.
    expect(proof?.if).toBe("github.event_name == 'pull_request'");
    const grades = steps.filter((s) => s.name?.startsWith('Grade '));
    expect(grades).toHaveLength(3);
    expect(steps.indexOf(grades.at(-1) as Step)).toBeLessThan(steps.length - 1);
  });

  it("a pull request's objects reach its next push, and never main's caches", () => {
    const hands = (s: Step) => s.run?.includes('scripts/ci/handover.ts') ?? false;
    const fetches = Object.entries(ciJobs).flatMap(([id, { steps }]) =>
      steps.filter((s) => hands(s)).map((s) => ({ id, run: s.run ?? '', if: s.if })),
    );
    expect(fetches.length).toBeGreaterThan(0);
    // Objects: pull requests only. Off one, only clang-tidy's verdicts are taken.
    const offPulls = fetches.filter((s) => !s.if?.includes("github.event_name == 'pull_request'"));
    expect(offPulls.map(({ id, run }) => [id, run])).toEqual([
      ['detect', "bun run scripts/ci/handover.ts fetch build/dev/tidy-cache 'objects-tidy-*'"],
      ['fill', "bun run scripts/ci/handover.ts fetch build/dev/tidy-cache 'objects-tidy-*'"],
    ]);
    // Given after red tests too, and not when nothing was fetched before it.
    const packs = fetches.filter((s) => s.run.includes('handover.ts pack'));
    expect(packs.map(({ id }) => id)).toEqual(['build', 'sanitizers', 'release', 'tidy']);
    for (const pack of packs)
      expect(pack.if).toBe('$' + "{{ !cancelled() && github.event_name == 'pull_request' }}");
  });
});
