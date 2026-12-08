import { describe, expect, it } from 'bun:test';

import { GATE_STEPS } from './gate.ts';
import { loadGuards } from './guard.ts';

describe('the guard registry', () => {
  it('bin/check runs the discovered guards on every change', () => {
    const step = GATE_STEPS.find((s) => s.id === 'guards');
    expect(step?.argv).toEqual(['bun', 'run', 'scripts/lint/index.ts']);
    expect(step?.scope).toBe('always');
  });

  it('discovers every guard file, the scanner prototype guard included (#126)', async () => {
    const names = (await loadGuards()).map((g) => g.name);
    const files = [...new Bun.Glob('*.ts').scanSync({ cwd: `${import.meta.dir}/../lint` })].filter(
      (f) => f !== 'index.ts' && !f.endsWith('.test.ts') && !f.endsWith('-allowlist.ts'),
    );
    expect(names).toHaveLength(files.length);
    expect(names).toContain('grammar-scanner-prototypes');
  });
});
