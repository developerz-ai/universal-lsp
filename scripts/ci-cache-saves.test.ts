import { describe, expect, it } from 'bun:test';

import { type Plan, planCi } from './lib/ci-plan.ts';
import { REPO_ROOT } from './lib/git.ts';
import { type Context, filledIn, holds } from './lib/workflow-if.ts';

/**
 * Each cache entry has one writer. Two jobs that save the same key race for it, and the one that
 * lost uploaded for nothing; with none the entry is never made again, every later run pays for
 * that, and nothing says so. A matrix job says in its `if` which of its cells saves, and the cells
 * are the plan's: so the savers are counted here over the real cells of each kind of push to main.
 */
interface Step {
  id?: string;
  uses?: string;
  if?: string;
  with?: Record<string, string>;
}
interface Job {
  if?: string;
  steps: Step[];
}
const text = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const jobs = (Bun.YAML.parse(text) as { jobs: Record<string, Job> }).jobs;

const OS = { 'macos-15': 'macOS', 'windows-2025': 'Windows' };
const LINT = ['1/3', '2/3', '3/3'].map((shard) => ({ shard }));

/** The cells of each job a push with this plan starts. A job with no matrix is one cell. */
function cellsOf({ dev, asan, build, portability, fill }: Plan): Record<string, Context[]> {
  const planned: Record<string, Context[]> = {
    build: dev.map((cell) => ({ ...cell })),
    sanitizers: asan.map((shard) => ({ shard })),
    release: build ? [{}] : [],
    portability: portability.map((cell) => ({ ...cell })),
    tidy: LINT,
    fill: fill.map((cell) => ({ ...cell })),
  };
  const rest = Object.keys(jobs).filter((id) => !(id in planned));
  return { ...planned, ...Object.fromEntries(rest.map((id) => [id, [{}]])) };
}

/** Each key a run writes when it found none of them, once for each job that writes it. */
function saved(plan: Plan): string[] {
  return Object.entries(cellsOf(plan)).flatMap(([id, cells]) =>
    cells.flatMap((matrix, index) => {
      const context: Context = {
        github: { event_name: 'push', ref: 'refs/heads/main', sha: 'sha' },
        matrix,
        strategy: { 'job-index': index },
        runner: { os: OS[matrix.runner as keyof typeof OS] ?? 'Linux' },
        steps: { 'ccache-stats': { outputs: { misses: '7' } } },
      };
      const steps = jobs[id]?.steps ?? [];
      const keyOf = (key = ''): string => {
        const from = /steps\.([\w-]+)\.outputs\.cache-primary-key/.exec(key)?.[1];
        const restore = steps.find((step) => step.id === from && from !== undefined);
        // What the image and the hash are is the same in every job of a run.
        const known = (restore?.with?.key ?? key)
          .replace(/\$\{\{ steps\.image\S* \}\}/, 'image')
          .replace(/\$\{\{ hashFiles\(.*?\) \}\}/, 'pins');
        return filledIn(known, context);
      };
      return steps
        .filter((step) => step.uses?.startsWith('actions/cache/save@') && holds(step.if, context))
        .map((step) => keyOf(step.with?.key));
    }),
  );
}

const push = (proven: boolean, changed: string[]) =>
  planCi({
    event: 'push',
    changed,
    portable: changed,
    releaseOnly: false,
    proven,
    reach: 'narrow',
  });
const ENGINE = ['engine/src/lsp/hierarchy.cpp'];
const FSEVENTS = ['engine/src/watch/fsevents.cpp'];

describe('a push to main that found no cache', () => {
  const always = [
    'apt-build-image',
    'apt-format-image',
    'apt-release-image',
    'apt-scripts-image',
    'apt-tidy-image',
    'ccache-Linux-asan-sha',
    'ccache-Linux-dev-clang-sha',
    'ccache-Linux-dev-gcc-1-sha',
    'ccache-Linux-dev-gcc-2-sha',
    'ccache-Linux-release-sha',
    'ccache-Windows-dev-clang-1-sha',
    'ccache-Windows-dev-clang-2-sha',
    'cpm-Linux-pins',
    'cpm-Windows-pins',
    'tidy-Linux-sha',
  ];
  for (const proven of [true, false])
    it(`saves every entry, each from one job (${proven ? 'proven' : 'unproven'})`, () => {
      // Sorted and not made unique: a second writer is a second line.
      expect(saved(push(proven, ENGINE)).sort()).toEqual(always);
      const mac = ['ccache-macOS-dev-clang-1-sha', 'cpm-macOS-pins'];
      expect(saved(push(proven, FSEVENTS)).sort()).toEqual([...always, ...mac].sort());
    });

  it('and no other event saves any', () => {
    for (const { steps } of Object.values(jobs))
      for (const { uses, if: when } of steps)
        if (uses?.startsWith('actions/cache/save@') && when !== undefined)
          expect(when).toStartWith(
            "github.event_name == 'push' && github.ref == 'refs/heads/main'",
          );
    // The one without a condition of its own: its job has it.
    expect(jobs['tidy-cache']?.if).toBe(
      "github.event_name == 'push' && github.ref == 'refs/heads/main'",
    );
  });
});
