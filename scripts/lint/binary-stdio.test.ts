import { describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { CALL, firstStatement, run } from './binary-stdio.ts';

const MAIN_OK = `#include "x.hpp"\nint main(int argc, char** argv) {\n    ${CALL}\n    return 0;\n}\n`;
const MAIN_LATE = `int main(int argc, char** argv) {\n    // wiring\n    auto x = 1;\n    ${CALL}\n}\n`;

describe('binary-stdio guard', () => {
  it('reads the first statement of main, skipping comments', () => {
    expect(firstStatement(MAIN_OK)).toBe(CALL);
    expect(firstStatement(MAIN_LATE)).toBe('auto x = 1;');
    expect(firstStatement('void f() {}')).toBeNull();
  });

  it('fires on an entrypoint that does not start with the call', async () => {
    const root = mkdtempSync(join(tmpdir(), 'binary-stdio-'));
    try {
      mkdirSync(join(root, 'cli'));
      mkdirSync(join(root, 'daemon'));
      writeFileSync(join(root, 'cli', 'main.cpp'), MAIN_OK);
      writeFileSync(join(root, 'daemon', 'main.cpp'), MAIN_LATE);
      const findings = await run(root);
      expect(findings.map((f) => f.file)).toEqual(['daemon/main.cpp']);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  it('holds for this tree', async () => {
    expect(await run()).toEqual([]);
  });
});
