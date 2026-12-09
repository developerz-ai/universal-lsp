import { describe, expect, it } from 'bun:test';
import { existsSync } from 'node:fs';

import { REPO_ROOT } from './lib/git.ts';

/**
 * docs/engine/dz-cutover.md maps each of the 11 dz contract items (plan 101
 * slice 26) to the tests that prove it. A renamed or deleted test must break
 * this, not silently orphan the doc.
 *
 * Reference forms, backticked in the Contract table:
 *   `path.cpp::Suite.Name`   TEST/TEST_F(Suite, Name) must be in that file
 *   `path.ts::words~of~it`   the it(...) title (`~` = space) must be in that file
 *   `CMakeLists.txt::name`   an add_test(NAME name ...) registration in that file
 *   `path`                   the file must exist
 * A row with no test says GAP.
 */
const DOC = 'docs/engine/dz-cutover.md';
const doc = await Bun.file(`${REPO_ROOT}/${DOC}`).text();

const section = doc.split(/^## /m).find((s) => s.startsWith('Contract'));
const rows = new Map<number, string>();
for (const line of (section ?? '').split('\n')) {
  const m = /^\|\s*(\d+)\s*\|(.*)\|\s*$/.exec(line);
  if (m) rows.set(Number(m[1]), m[2] as string);
}

const refs = [...rows.entries()].flatMap(([item, text]) =>
  [...text.matchAll(/`([\w./-]+\.(?:cpp|ts|yml|md|txt))(?:::([\w.~-]+))?`/g)].map((m) => ({
    item,
    path: m[1] as string,
    name: m[2],
  })),
);

/**
 * Why `name` is not in `src` (the file at `path`), or null when it is:
 * a gtest `Suite.Name` in a .cpp, an `add_test(NAME <name>` CTest registration
 * in a CMakeLists.txt, an it() title (`~` = space) anywhere else.
 */
function refProblem(path: string, name: string, src: string): string | null {
  if (path.endsWith('.cpp')) {
    const [suite, test] = name.split('.');
    return new RegExp(`\\bTEST(?:_F)?\\(\\s*${suite}\\s*,\\s*${test}\\s*\\)`).test(src)
      ? null
      : 'no TEST/TEST_F with that suite and name';
  }
  if (path.endsWith('CMakeLists.txt')) {
    const escaped = name.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
    return new RegExp(`\\badd_test\\(\\s*NAME\\s+${escaped}(?=[\\s)])`).test(src)
      ? null
      : 'no add_test(NAME ...) registration with that name';
  }
  return src.includes(name.replaceAll('~', ' ')) ? null : 'title not found';
}

describe('reference checks', () => {
  it('a CTest reference must be registered by add_test(NAME ...) in that file', () => {
    const cmake = 'add_test(NAME engine_cli_smoke.version COMMAND ulsp --version)\n';
    expect(refProblem('t/CMakeLists.txt', 'engine_cli_smoke.version', cmake)).toBeNull();
    // Named in a comment or another command is not a registration.
    expect(
      refProblem('t/CMakeLists.txt', 'engine_cli_smoke.version', '# engine_cli_smoke.version\n'),
    ).not.toBeNull();
    expect(refProblem('t/CMakeLists.txt', 'engine_cli_smoke.ver', cmake)).not.toBeNull();
  });
});

describe('dz-cutover doc', () => {
  it('has a row for each of the 11 contract items', () => {
    expect([...rows.keys()]).toEqual([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11]);
  });

  it('every row names a test or says GAP', () => {
    const bare = [...rows].filter(
      ([item, text]) => !refs.some((r) => r.item === item) && !/\bGAP\b/.test(text),
    );
    expect(bare.map(([item]) => item)).toEqual([]);
  });

  it('a CMakeLists.txt reference names the CTest it means: a bare build file proves nothing', () => {
    const bare = refs.filter((r) => r.path.endsWith('CMakeLists.txt') && !r.name);
    expect(bare.map((r) => `#${r.item} ${r.path}`)).toEqual([]);
  });

  it('every referenced file exists and contains the named test', async () => {
    expect(refs.length).toBeGreaterThan(0);
    const missing: string[] = [];
    for (const { item, path, name } of refs) {
      const label = `#${item} ${path}${name ? `::${name}` : ''}`;
      if (!existsSync(`${REPO_ROOT}/${path}`)) {
        missing.push(`${label} (no such file)`);
        continue;
      }
      if (!name) continue;
      const problem = refProblem(path, name, await Bun.file(`${REPO_ROOT}/${path}`).text());
      if (problem) missing.push(`${label} (${problem})`);
    }
    expect(missing).toEqual([]);
  });
});
