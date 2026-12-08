import { describe, expect, it } from 'bun:test';

import { UNKNOWN_BASE } from '../lib/git.ts';
import { PerfGateError } from './gate.ts';
import {
  affectedKernels,
  benchLine,
  callgrindTotal,
  KERNEL_SOURCES,
  type Measured,
  microFailed,
  record,
  verdicts,
} from './micro.ts';

const kernels = Object.keys(KERNEL_SOURCES);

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

  it('refuses to compare counts of another toolchain', () => {
    expect(() => verdicts({ ...measured, toolchain: 'clang 20' }, baseline)).toThrow(
      'compare only within one toolchain',
    );
  });

  it('records instructions at ±3% and allocations at ±2%', () => {
    const r = record(measured, 'box');
    expect(r.metrics['position.instructions']?.tolerance).toBe(0.03);
    expect(r.metrics['position.allocs']?.tolerance).toBe(0.02);
    expect(r.corpus).toBe('micro');
  });
});
