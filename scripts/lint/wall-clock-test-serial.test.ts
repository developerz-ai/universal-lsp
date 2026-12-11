import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './wall-clock-test-serial.ts';

const PATH = 'tests/engine/lsp/CMakeLists.txt';
const SUITE = 'engine_lsp_latency_test';

/** The registration as it stood before SERIAL: a wall-clock p99 assertion beside parallel suites. */
const registration = (flags: string) =>
  `${[
    `# Hover latency while this repository indexes in the background.`,
    `ulsp_add_test(${SUITE}`,
    `    SOURCES lsp_latency_test.cpp`,
    `    LINK    ulsp::index`,
    `    LABELS  integration${flags}`,
    `)`,
    `target_compile_definitions(${SUITE} PRIVATE`,
    `    ULSP_POLYGLOT_FIXTURE="fixture")`,
  ].join('\n')}\n`;

describe('wall-clock-test-serial', () => {
  it('flags the latency registration without SERIAL, on the registration line', async () => {
    const fx = await fixture({ [PATH]: registration('') });
    try {
      const findings = await run(fx.root);
      expect(findings).toHaveLength(1);
      expect(findings[0]?.file).toBe(PATH);
      expect(findings[0]?.line).toBe(2);
      expect(findings[0]?.message).toContain(SUITE);
      expect(findings[0]?.message).toContain('SERIAL');
    } finally {
      fx.dispose();
    }
  });

  it('passes the same registration with SERIAL', async () => {
    const fx = await fixture({ [PATH]: registration('\n    SERIAL') });
    try {
      expect(await run(fx.root)).toEqual([]);
    } finally {
      fx.dispose();
    }
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });

  it('rejects SERIAL embedded in another argument or in a later command', async () => {
    for (const input of [
      registration('-SERIAL'),
      `ulsp_add_test(${SUITE} LABELS integration)\nother_command(SERIAL)\n`,
      `ulsp_add_test(${SUITE} LABELS "SERIAL")\n`,
      `ulsp_add_test(${SUITE} LABELS integration # SERIAL\n)\n`,
    ]) {
      const fx = await fixture({ [PATH]: input });
      try {
        expect(await run(fx.root)).toHaveLength(1);
      } finally {
        fx.dispose();
      }
    }
  });

  it('accepts SERIAL on an inline registration', async () => {
    const fx = await fixture({ [PATH]: `ulsp_add_test(${SUITE} SERIAL)\n` });
    try {
      expect(await run(fx.root)).toEqual([]);
    } finally {
      fx.dispose();
    }
  });
});
