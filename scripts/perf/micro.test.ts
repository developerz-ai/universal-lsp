import { describe, expect, it } from 'bun:test';

import { REPO_ROOT, UNKNOWN_BASE } from '../lib/git.ts';
import { PerfGateError } from './gate.ts';
import {
  affectedKernels,
  benchLine,
  callgrindTotal,
  GLOBAL_SOURCES,
  KERNEL_SOURCES,
  type Measured,
  microFailed,
  orphanedPins,
  record,
  verdicts,
} from './micro.ts';

const kernels = Object.keys(KERNEL_SOURCES);

function checkMicroWorkflow(yml: string) {
  const workflow = Bun.YAML.parse(yml) as {
    defaults?: { run?: { shell?: string } };
    jobs: Record<
      string,
      {
        if?: unknown;
        'continue-on-error'?: unknown;
        retries?: unknown;
        'runs-on'?: unknown;
        defaults?: { run?: { shell?: string } };
        steps: {
          name?: string;
          if?: unknown;
          'continue-on-error'?: unknown;
          run?: string;
          shell?: string;
        }[];
      }
    >;
  };
  const job = workflow.jobs.micro;
  expect(job).toBeDefined();
  expect(job).not.toHaveProperty('if');
  expect(job).not.toHaveProperty('continue-on-error');
  expect(job).not.toHaveProperty('retries');
  const gates = job?.steps.filter((step) => step.name === 'Gate') ?? [];
  expect(gates).toHaveLength(1);
  const gate = gates[0];
  expect(gate).not.toHaveProperty('if');
  expect(gate).not.toHaveProperty('continue-on-error');
  const shell = gate?.shell ?? job?.defaults?.run?.shell ?? workflow.defaults?.run?.shell;
  // GitHub's unspecified shell is Bash on the pinned Linux runner.
  if (shell === undefined) expect(job?.['runs-on']).toBe('ubuntu-latest');
  else expect(shell).toBe('bash');
  expect(gate?.run?.trim()).toBe(
    [
      'scope=()',
      'if [ -n "$CHANGED_FROM" ]; then scope=(--changed-from "$CHANGED_FROM"); fi',
      `bun run scripts/perf/micro.ts --bench build/perf/tests/engine/perf/engine_micro_bench "\${scope[@]}"`,
    ].join('\n'),
  );
}

describe('micro gate: which kernels a change reaches', () => {
  it('runs only the kernels whose sources changed', () => {
    expect(affectedKernels(['engine/src/text/position.cpp'], kernels)).toEqual(['position']);
    expect(affectedKernels(['analysis/src/search/bm25.cpp'], kernels)).toEqual([
      'search_build',
      'search_query',
    ]);
    expect(
      affectedKernels(['docs/engine/performance.md', 'engine/src/lsp/wire.cpp'], kernels),
    ).toEqual([]);
  });

  it('runs every kernel for the bench itself, the toolchain, or an unknown base', () => {
    for (const f of ['tests/engine/perf/micro_kernels.cpp', 'CMakePresets.json', UNKNOWN_BASE]) {
      expect(affectedKernels([f], kernels)).toEqual(kernels);
    }
  });

  it('micro.yml starts on every path a kernel depends on, or the gate never runs for it', async () => {
    const yml = await Bun.file(`${REPO_ROOT}/.github/workflows/micro.yml`).text();
    const block = yml.slice(yml.indexOf('pull_request:'), yml.indexOf('schedule:'));
    const filters = [...block.matchAll(/^ {6}- (\S+)$/gm)].map((m) => m[1] ?? '');
    expect(filters.length).toBeGreaterThan(0);
    const covered = (source: string) =>
      filters.some((f) => (f.endsWith('/**') ? source.startsWith(f.slice(0, -2)) : f === source));
    const sources = [...GLOBAL_SOURCES, ...Object.values(KERNEL_SOURCES).flat()];
    expect(sources.filter((s) => !covered(s))).toEqual([]);
  });

  it('refuses a kernel nobody mapped to its sources', () => {
    expect(() => affectedKernels(['engine/src/text/x.cpp'], [...kernels, 'new_one'])).toThrow(
      'KERNEL_SOURCES',
    );
  });

  it('micro.yml has no retry or skip escape hatch on the job or the Gate step', async () => {
    const yml = await Bun.file(`${REPO_ROOT}/.github/workflows/micro.yml`).text();
    checkMicroWorkflow(yml);
    checkMicroWorkflow(
      yml.replace('      - name: Gate\n', '      - name: Gate\n        shell: bash\n'),
    );
    checkMicroWorkflow(
      yml.replace('  micro:\n', '  micro:\n    defaults:\n      run:\n        shell: bash\n'),
    );
    checkMicroWorkflow(yml.replace('jobs:\n', 'defaults:\n  run:\n    shell: bash\njobs:\n'));
    checkMicroWorkflow(
      yml
        .replace('jobs:\n', 'defaults:\n  run:\n    shell: true {0}\njobs:\n')
        .replace('      - name: Gate\n', '      - name: Gate\n        shell: bash\n'),
    );
    for (const changed of [
      yml.replace('  micro:\n', `  micro:\n    if: \${{ false }}\n`),
      yml.replace('      - name: Gate\n', `      - name: Gate\n        if: \${{ false }}\n`),
      yml.replace(`"\${scope[@]}"`, `"\${scope[@]}" || bun run scripts/perf/micro.ts`),
      yml.replace(`"\${scope[@]}"`, `"\${scope[@]}" || true`),
      yml.replace('      - name: Gate\n', '      - name: Gate\n        continue-on-error: true\n'),
      yml.replace('      - name: Gate\n', '      - name: Gate\n        shell: bash -n {0}\n'),
      yml.replace('      - name: Gate\n', '      - name: Gate\n        shell: true {0}\n'),
      yml.replace(
        '  micro:\n',
        '  micro:\n    defaults:\n      run:\n        shell: bash -n {0}\n',
      ),
      yml.replace('jobs:\n', 'defaults:\n  run:\n    shell: true {0}\njobs:\n'),
      yml.replace('runs-on: ubuntu-latest', 'runs-on: windows-latest'),
    ]) {
      expect(() => checkMicroWorkflow(changed)).toThrow();
    }
  });
});

describe('micro gate: reading the tools', () => {
  it('reads the collected total from a callgrind out file', () => {
    expect(callgrindTotal('events: Ir\nsummary: 1234\ntotals: 1234\n')).toBe(1234);
  });

  it('fails loudly when the measured frame collected nothing', () => {
    expect(() => callgrindTotal('events: Ir\ntotals: 0\n')).toThrow('micro_kernel_measured');
    expect(() => callgrindTotal('events: Ir\n')).toThrow(PerfGateError);
  });

  it('reads the bench line', () => {
    const line = benchLine(
      'noise\njson {"kernel":"position","checksum":7,"allocs":3,"alloc_bytes":96,"toolchain":"gcc 13.3.0"}\n',
    );
    expect(line).toEqual({
      kernel: 'position',
      checksum: 7,
      allocs: 3,
      alloc_bytes: 96,
      toolchain: 'gcc 13.3.0',
    });
  });
});

describe('micro gate: verdicts', () => {
  const measured: Measured = {
    toolchain: 'gcc 13.3.0',
    metrics: { 'position.instructions': 1000, 'position.allocs': 10, 'position.alloc_bytes': 100 },
  };
  const baseline = {
    ...record(measured, 'test'),
    metrics: {
      ...record(measured, 'test').metrics,
      'interner.instructions': { value: 5, tolerance: 0.03, better: 'lower' as const },
    },
  };

  it('compares only the kernels it measured', () => {
    const rows = verdicts(measured, baseline);
    expect(rows.map((r) => r.metric).sort()).toEqual([
      'position.alloc_bytes',
      'position.allocs',
      'position.instructions',
    ]);
    expect(microFailed(rows)).toBe(false);
  });

  it('fails a count that moved past its tolerance in either direction', () => {
    const up = { ...measured, metrics: { ...measured.metrics, 'position.instructions': 1031 } };
    expect(microFailed(verdicts(up, baseline))).toBe(true);
    const down = { ...measured, metrics: { ...measured.metrics, 'position.allocs': 9 } };
    expect(microFailed(verdicts(down, baseline))).toBe(true);
    const within = { ...measured, metrics: { ...measured.metrics, 'position.instructions': 1029 } };
    expect(microFailed(verdicts(within, baseline))).toBe(false);
  });

  it('names pinned kernels the bench no longer lists', () => {
    expect(orphanedPins(baseline, ['position', 'interner'])).toEqual([]);
    expect(orphanedPins(baseline, ['interner'])).toEqual(['position']);
  });

  it('refuses to compare counts of another toolchain', () => {
    expect(() => verdicts({ ...measured, toolchain: 'clang 20' }, baseline)).toThrow(
      'compare only within one toolchain',
    );
  });

  it('gives the same verdict on repeated runs of unchanged inputs', () => {
    const a = verdicts(measured, baseline);
    const b = verdicts(
      { ...measured, metrics: { ...measured.metrics } },
      {
        ...baseline,
        metrics: { ...baseline.metrics },
      },
    );
    expect(b).toEqual(a);
    expect(microFailed(b)).toBe(microFailed(a));
    expect(microFailed(a)).toBe(false);
  });

  it('rejects a large instruction-count regression', () => {
    const spike = {
      ...measured,
      metrics: { ...measured.metrics, 'position.instructions': 2000 },
    };
    const rows = verdicts(spike, baseline);
    expect(rows.find((r) => r.metric === 'position.instructions')?.verdict).toBe('regressed');
    expect(microFailed(rows)).toBe(true);
  });

  it('fails a measured count the baseline does not pin', () => {
    const { 'position.allocs': _dropped, ...rest } = baseline.metrics;
    const rows = verdicts(measured, { ...baseline, metrics: rest });
    expect(rows.find((r) => r.metric === 'position.allocs')?.verdict).toBe('missing');
    expect(microFailed(rows)).toBe(true);
  });

  it('records a scoped run over the previous pins, never across toolchains', () => {
    const merged = record(measured, 'box', baseline);
    expect(Object.keys(merged.metrics)).toContain('interner.instructions');
    expect(merged.metrics['position.instructions']?.value).toBe(1000);
    const other = record({ ...measured, toolchain: 'clang 20' }, 'box', baseline);
    expect(Object.keys(other.metrics)).not.toContain('interner.instructions');
  });

  it('records instructions at ±3% and allocations at ±2%', () => {
    const r = record(measured, 'box');
    expect(r.metrics['position.instructions']?.tolerance).toBe(0.03);
    expect(r.metrics['position.allocs']?.tolerance).toBe(0.02);
    expect(r.corpus).toBe('micro');
  });
});
