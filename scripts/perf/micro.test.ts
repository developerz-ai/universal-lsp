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

/** How micro.yml could pass, or stay silent, without the bench agreeing. */
function gateEscapes(yml: string): string[] {
  interface Defaults {
    defaults?: { run?: { shell?: string } };
  }
  interface Step {
    name?: string;
    run?: string;
    if?: string;
    shell?: string;
    'continue-on-error'?: unknown;
  }
  type Job = Step & Defaults & { retries?: unknown; 'runs-on'?: string; steps: Step[] };
  const workflow = Bun.YAML.parse(yml) as Defaults & { jobs: { micro: Job } };
  const job = workflow.jobs.micro;
  const gates = job.steps.filter((s) => s.run?.includes('scripts/perf/micro.ts'));
  if (gates.length !== 1) return [`${gates.length} steps run the gate`];
  const found: string[] = [];
  for (const [where, part] of [
    ['job', job],
    ['Gate', gates[0] as Step],
  ] as const) {
    if (part.if !== undefined) found.push(`${where}: if`);
    if (part['continue-on-error'] !== undefined) found.push(`${where}: continue-on-error`);
  }
  if (job.retries !== undefined) found.push('job: retries');
  // `true {0}` and `bash -n {0}` run nothing. Unset, the shell is bash on a Linux runner.
  const shell = gates[0]?.shell ?? job.defaults?.run?.shell ?? workflow.defaults?.run?.shell;
  if (shell === undefined ? !job['runs-on']?.startsWith('ubuntu-') : shell !== 'bash')
    found.push('Gate: shell');
  // To the letter: one plain invocation, last, so that its exit code is the step's.
  const script = [
    'scope=()',
    'if [ -n "$CHANGED_FROM" ]; then scope=(--changed-from "$CHANGED_FROM"); fi',
    `bun run scripts/perf/micro.ts --bench build/perf/tests/engine/perf/engine_micro_bench "$${'{scope[@]}'}"`,
  ].join('\n');
  if (gates[0]?.run?.trim() !== script) found.push('Gate: command');
  return found;
}

describe('micro gate: which kernels a change reaches', () => {
  it('runs only the kernels whose sources changed', () => {
    expect(affectedKernels(['engine/src/text/position.cpp'], kernels)).toEqual(['position']);
    expect(affectedKernels(['analysis/src/search/bm25.cpp'], kernels)).toEqual([
      'search_build',
      'search_query',
    ]);
    expect(affectedKernels(['plugins/swift/queries/tags.scm'], kernels)).toEqual(['load_swift']);
    expect(
      affectedKernels(['docs/engine/performance.md', 'engine/src/lsp/wire.cpp'], kernels),
    ).toEqual([]);
  });

  it('knows every kernel the bench lists', async () => {
    const file = 'tests/engine/perf/micro_kernels.cpp';
    const source = await Bun.file(`${REPO_ROOT}/${file}`).text();
    const table = source.slice(source.indexOf('kAll'));
    const names = [...table.matchAll(/KernelSpec\{"(\w+)"|\{\.name = "(\w+)"|^\s*\{"(\w+)",/gm)];
    const listed = names.map((m) => m[1] ?? m[2] ?? m[3]);
    expect(listed.length).toBeGreaterThan(0);
    // The rest are made of official_rows(), which has one for each plugins/<dir>.
    const manifest = new Bun.Glob('plugins/*/plugin.lua');
    const plugins = [...manifest.scanSync(REPO_ROOT)].map((f) => `load_${f.split('/')[1]}`);
    expect(source).toContain('"load_" + std::string(row.dir)');
    expect(plugins.length).toBeGreaterThan(0);
    expect([...kernels].sort()).toEqual([...listed, ...plugins].sort() as string[]);
    expect(affectedKernels(['plugins/python/plugin.lua'], kernels)).toEqual([
      'types_python',
      'load_python',
    ]);
  });

  it('runs every kernel for the bench itself, the toolchain, or an unknown base', () => {
    for (const f of ['tests/engine/perf/micro_kernels.cpp', 'CMakePresets.json', UNKNOWN_BASE]) {
      expect(affectedKernels([f], kernels)).toEqual(kernels);
    }
  });

  it('micro.yml starts on every path a kernel depends on, or the gate never runs for it', async () => {
    const yml = await Bun.file(`${REPO_ROOT}/.github/workflows/micro.yml`).text();
    const block = yml.slice(yml.indexOf('pull_request:'), yml.indexOf('workflow_dispatch:'));
    const filters = [...block.matchAll(/^ {6}- (\S+)$/gm)].map((m) => m[1] ?? '');
    expect(filters.length).toBeGreaterThan(0);
    const covered = (source: string) =>
      filters.some((f) => (f.endsWith('/**') ? source.startsWith(f.slice(0, -2)) : f === source));
    const sources = [...GLOBAL_SOURCES, ...Object.values(KERNEL_SOURCES).flat()];
    expect(sources.filter((s) => !covered(s))).toEqual([]);
  });

  it('micro.yml measures once, with no way to skip, ignore or retry the verdict', async () => {
    const yml = await Bun.file(`${REPO_ROOT}/.github/workflows/micro.yml`).text();
    expect(gateEscapes(yml)).toEqual([]);

    // The parsed workflow, not its text: each of these once passed a regex guard.
    const at = (line: string, extra: string) => yml.replace(line, `${line}\n${extra}`);
    const never = `if: $${'{{ false }}'}`;
    expect(gateEscapes(at('    timeout-minutes: 25', `    ${never}`))).toEqual(['job: if']);
    expect(gateEscapes(at('      - name: Gate', `        ${never}`))).toEqual(['Gate: if']);
    expect(gateEscapes(at('      - name: Gate', '        continue-on-error: true'))).toEqual([
      'Gate: continue-on-error',
    ]);
    const command = /bun run scripts\/perf\/micro\.ts .*/.exec(yml)?.[0] as string;
    for (const retried of [
      `${command} || ${command}`,
      `for i in 1 2 3; do ${command} && break; done`,
      `retry 3 ${command}`,
      `${command} || true`,
      `trap 'exit 0' EXIT\n          ${command}`,
    ])
      expect(gateEscapes(yml.replace(command, retried))).toEqual(['Gate: command']);

    expect(gateEscapes(at('  micro:', '    retries: 2'))).toEqual(['job: retries']);
    expect(gateEscapes(yml.replace('runs-on: ubuntu-latest', 'runs-on: windows-latest'))).toEqual([
      'Gate: shell',
    ]);
    // The shell of the step, of its job, of the workflow: the nearest one decides.
    const step = (shell: string) => at('      - name: Gate', `        shell: ${shell}`);
    const ofJob = (shell: string) =>
      at('  micro:', `    defaults:\n      run:\n        shell: ${shell}`);
    const ofAll = (text: string, shell: string) =>
      text.replace('jobs:\n', `defaults:\n  run:\n    shell: ${shell}\njobs:\n`);
    for (const idle of ['true {0}', 'bash -n {0}'])
      for (const changed of [step(idle), ofJob(idle), ofAll(yml, idle), ofAll(ofJob(idle), 'bash')])
        expect(gateEscapes(changed)).toEqual(['Gate: shell']);
    for (const same of [
      step('bash'),
      ofJob('bash'),
      ofAll(yml, 'bash'),
      ofAll(step('bash'), 'true {0}'),
    ])
      expect(gateEscapes(same)).toEqual([]);
  });

  it('refuses a kernel nobody mapped to its sources', () => {
    expect(() => affectedKernels(['engine/src/text/x.cpp'], [...kernels, 'new_one'])).toThrow(
      'KERNEL_SOURCES',
    );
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

  it('gives unchanged inputs one verdict, and still rejects a real regression', () => {
    const runs = Array.from({ length: 5 }, () => verdicts(structuredClone(measured), baseline));
    for (const rows of runs) expect(rows).toEqual(runs[0] as typeof rows);
    expect(microFailed(runs[0] ?? [])).toBe(false);
    const spike = { ...measured, metrics: { ...measured.metrics, 'position.instructions': 2000 } };
    const rows = verdicts(spike, baseline);
    expect(rows.find((r) => r.metric === 'position.instructions')?.verdict).toBe('regressed');
    expect(microFailed(rows)).toBe(true);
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

  it('fails a measured count the baseline does not pin', () => {
    const { 'position.allocs': _dropped, ...rest } = baseline.metrics;
    const rows = verdicts(measured, { ...baseline, metrics: rest });
    expect(rows.find((r) => r.metric === 'position.allocs')?.verdict).toBe('no baseline');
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

  it('gives what loading a language costs room for one more pattern, not for a slow one', () => {
    const load = { toolchain: 'gcc', metrics: { 'load_swift.instructions': 100 } };
    const pins = record(load, 'box');
    const failed = (count: number) =>
      microFailed(verdicts({ ...load, metrics: { 'load_swift.instructions': count } }, pins));
    expect([failed(120), failed(80), failed(130), failed(70)]).toEqual([false, false, true, true]);
  });
});
