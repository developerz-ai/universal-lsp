import { describe, expect, it } from 'bun:test';

import { BUILD_LANE_SCRIPTS, computeAffected, UNKNOWN_BASE } from './affected.ts';
import { REPO_ROOT, trackedFiles } from './git.ts';
import { importClosure } from './script-imports.ts';
import { selection, shardArgv } from './suite-shards.ts';

describe('computeAffected', () => {
  it('fans out through the one-way dependency graph', () => {
    // graph-lite is the base of the stack: touching it re-verifies its consumers.
    const a = computeAffected(['graph-lite/src/storage.cpp']);
    expect(a.subsystems).toEqual(['graph-lite', 'engine', 'analysis', 'daemon', 'cli']);
  });

  it('does not walk the dependency graph backwards', () => {
    // The whole point of the boundary: an engine change can never affect graph-lite.
    const a = computeAffected(['engine/src/transport.cpp']);
    expect(a.subsystems).not.toContain('graph-lite');
    expect(a.subsystems).toEqual(['engine', 'analysis', 'daemon', 'cli']);
  });

  it('treats a graph-lite test change as a graph-lite change', () => {
    expect(computeAffected(['tests/graph-lite/traversal_test.cpp']).subsystems).toContain(
      'graph-lite',
    );
  });

  it('treats a language binding as graph-lite: the release lane alone runs its tests', () => {
    expect(computeAffected(['bindings/ruby/lib/graph_lite.rb']).subsystems).toContain('graph-lite');
  });

  it('knows of every directory whether a build lane tests it', async () => {
    // `bindings/` was in neither list, so a broken binding merged with no lane having run it.
    // These are judged by the guards or the deep checks; what a build reads of them is owned
    // file by file.
    const elsewhere =
      '.claude .devcontainer .dz .github .vscode assets bench bin docker docs evals packages ' +
      'packaging scripts tests/corpus tests/qa';
    const unbuilt = (await trackedFiles())
      .filter((file) => file.includes('/') && !computeAffected([file]).buildNeeded)
      .map((file) => /^(?:tests\/)?[^/]+/.exec(file)?.[0]);
    expect([...new Set(unbuilt)].sort()).toEqual(elsewhere.split(' '));
  });

  it('treats an analysis test change as an analysis change', () => {
    expect(computeAffected(['tests/analysis/grammar_registry_test.cpp']).subsystems).toEqual([
      'analysis',
      'daemon',
      'cli',
    ]);
  });

  it('widens to everything when a third-party pin changes', () => {
    const a = computeAffected(['third_party/manifest.json']);
    expect(a.fullGate).toBe(true);
    expect(a.subsystems).toHaveLength(6);
  });

  it('widens to everything on a build-config change', () => {
    const a = computeAffected(['cmake/Sanitizers.cmake']);
    expect(a.fullGate).toBe(true);
    expect(a.subsystems).toHaveLength(5 + 1);
  });

  // The build lanes run a few scripts (below). Any other one — a guard, the local
  // gate, dev-time QA, release or perf tooling, a script test — changes what the
  // whole-tree lane checks, not what compiles.
  it('skips the build for a script, command or workflow no build lane runs', () => {
    for (const f of [
      'scripts/lint/agent-docs.ts',
      'scripts/qa/scip.ts',
      'scripts/release/npm.ts',
      'scripts/perf/trend.ts',
      'scripts/ci-parity.test.ts',
      'scripts/lib/worktrees.ts',
      'scripts/check.ts',
      'scripts/format.ts',
      'bin/dev',
      '.clang-format',
      '.github/workflows/micro.yml',
    ])
      expect({ f, build: computeAffected([f]).buildNeeded }).toEqual({ f, build: false });
    for (const f of [...BUILD_LANE_SCRIPTS, '.github/workflows/ci.yml', 'bunfig.toml'])
      expect({ f, full: computeAffected([f]).fullGate }).toEqual({ f, full: true });
  });

  it('knows every script a build lane runs, imports included, and that none runs bin/', async () => {
    const ci = Bun.YAML.parse(await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text()) as {
      jobs: Record<string, { steps: Array<{ run?: string }> }>;
    };
    // guards runs on every change; tidy has its own scope and its own list
    // (TIDY_DRIVER); the aggregate runs no script. Any other job is a build lane.
    const lanes = Object.entries(ci.jobs).filter(
      ([id]) => !['guards', 'scripts', 'tidy', 'ci'].includes(id),
    );
    const runs = lanes.flatMap(([, job]) => job.steps.map((step) => step.run ?? ''));
    // What suite-shard.ts starts: the gate's own steps.
    const whole = selection([[]], { index: 1, total: 1 });
    for (const tree of ['dev', 'asan'] as const)
      runs.push(...Object.values(shardArgv(tree, whole)).map((argv) => argv.join(' ')));
    const scripts = runs
      .flatMap((run) => [...run.matchAll(/(?:^|\s)(scripts\/[\w./-]+)/g)].map((m) => m[1] ?? ''))
      .filter((script) => script !== 'scripts/tidy.ts');
    expect(scripts.length).toBeGreaterThan(4);
    expect(await importClosure(REPO_ROOT, scripts)).toEqual([...BUILD_LANE_SCRIPTS].sort());
    expect(runs.filter((run) => /(?:^|\s)bin\//.test(run))).toEqual([]);
  });

  it('builds for every file outside a subsystem that a CMake file names', async () => {
    // docs/engine/cli.md is replayed by a suite and packaging/agents is embedded:
    // "docs-only" must not skip the one lane that checks them.
    const named = new Set<string>(['tests/CMakeLists.txt']);
    for (const file of await trackedFiles(['*CMakeLists.txt', '*.cmake'])) {
      if (file.startsWith('tests/plugins/cmake/')) continue; // A sample of the language.
      const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
      for (const [, path = ''] of text.matchAll(/_SOURCE_DIR\}\/([\w./-]+)/g)) named.add(path);
    }
    expect(named).toContain('docs/engine/cli.md');
    const isDir = (p: string) => !/\.\w+$/.test(p);
    const skipped = [...named]
      .filter((p) => /^(?:docs|packaging|tests|third_party|cmake|plugins|bench|evals)\b/.test(p))
      .filter((p) => !computeAffected([isDir(p) ? `${p}/x` : p]).buildNeeded);
    expect(skipped).toEqual([]);
  });

  it('builds for every file outside a subsystem that a build lane reads', async () => {
    // A later push of a pull request is planned from what it adds (judged-tree.ts). A binding
    // corrected after the C ABI it follows then built nothing, and no run tested it.
    const named = new Set<string>();
    for (const file of [...BUILD_LANE_SCRIPTS, 'tests/graph-lite/bindings/run.sh']) {
      const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
      for (const [, path = ''] of text.matchAll(
        /(?:'|\$repo\/)((?:bindings|docs|bench|tests\/corpus)\/[\w./-]+)/g,
      ))
        named.add(path);
    }
    const isDir = (p: string) => !/\.\w+$/.test(p);
    const read = [...named].map((p) => (isDir(p) ? `${p}/x` : p)).sort();
    expect(read).toContain('bindings/ruby/x');
    expect(read).toContain('docs/engine/dz-cutover.md');
    expect(read).toContain('bench/baselines/answers.json');
    expect(read).toContain('tests/corpus/manifest.json');
    expect(read.filter((p) => !computeAffected([p]).buildNeeded)).toEqual([]);
  });

  it('skips the build for a docs-only change but still reports it', () => {
    const a = computeAffected(['docs/spec.md', 'README.md']);
    expect(a.buildNeeded).toBe(false);
  });

  it('widens to everything when the base ref could not be resolved', () => {
    // A first push sends an all-zero `before` ref. The detector must fail CLOSED:
    // an empty list reads as "nothing changed" downstream, the build is skipped,
    // and CI reports green over a build it never ran. Nothing errors — which is
    // why this is asserted rather than trusted. (Caught on the very first CI run.)
    const a = computeAffected([UNKNOWN_BASE]);
    expect(a.fullGate).toBe(true);
    expect(a.buildNeeded).toBe(true);
  });

  it('never reports an empty selection as "nothing to do" for an unknown diff', () => {
    expect(computeAffected([UNKNOWN_BASE, 'docs/spec.md']).buildNeeded).toBe(true);
  });
});
