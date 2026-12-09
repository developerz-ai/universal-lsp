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
  [...text.matchAll(/`([\w./-]+\.(?:cpp|ts|yml|md|txt))(?:::([\w.,~-]+))?`/g)].map((m) => ({
    item,
    path: m[1] as string,
    name: m[2],
  })),
);

/**
 * `src` with its comments removed, so a commented-out declaration proves
 * nothing: bracket comments (`#[[ ... ]]`, `#[=[ ... ]=]`, multi-line) then `#`
 * to end of line in CMake, `//` and `/* *\/` in C++ and TS.
 * Approximate (a `#` or `//` inside a string is cut too): that can only hide a
 * live declaration, which fails the check loudly, never invent one.
 */
function live(path: string, src: string): string {
  if (path.endsWith('CMakeLists.txt'))
    return src.replace(/#\[(=*)\[[\s\S]*?\]\1\]/g, '').replace(/#.*$/gm, '');
  const uncommented = src.replace(/\/\*[\s\S]*?\*\//g, '').replace(/\/\/.*$/gm, '');
  return path.endsWith('.cpp') ? withoutIfZero(uncommented) : uncommented;
}

/**
 * C++ with every `#if 0` arm dropped (nested conditionals counted). Its
 * `#else`/`#elif` arm is kept: that is the one that compiles, or may.
 */
function withoutIfZero(src: string): string {
  const out: string[] = [];
  let depth = 0; // > 0 while inside an `#if 0` arm
  for (const line of src.split('\n')) {
    const directive = /^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$/.exec(line);
    if (depth > 0) {
      const kind = directive?.[1];
      if (kind === 'if' || kind === 'ifdef' || kind === 'ifndef') depth++;
      else if (kind === 'endif') depth--;
      else if (depth === 1 && kind === 'else') depth = 0;
      else if (depth === 1 && kind === 'elif' && !/^\s*0\s*$/.test(directive?.[2] ?? '')) depth = 0;
      continue;
    }
    if (directive?.[1] === 'if' && /^\s*0\s*$/.test(directive[2] ?? '')) {
      depth = 1;
      continue;
    }
    out.push(line);
  }
  return out.join('\n');
}

const escapeRegExp = (text: string) => text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/**
 * Why `name` is not declared in `src` (the file at `path`), or null when it is:
 * a gtest `Suite.Name` in a .cpp, an `add_test(NAME <name>` CTest registration
 * in a CMakeLists.txt, an `it(...)`/`test(...)` title (`~` = space) elsewhere.
 * Only live code counts.
 */
function refProblem(path: string, name: string, src: string): string | null {
  const code = live(path, src);
  if (path.endsWith('.cpp')) {
    const [suite = '', test = ''] = name.split('.');
    return new RegExp(
      `\\bTEST(?:_F)?\\(\\s*${escapeRegExp(suite)}\\s*,\\s*${escapeRegExp(test)}\\s*\\)`,
    ).test(code)
      ? null
      : 'no TEST/TEST_F with that suite and name';
  }
  if (path.endsWith('CMakeLists.txt')) {
    return new RegExp(`\\badd_test\\(\\s*NAME\\s+${escapeRegExp(name)}(?=[\\s)])`).test(code)
      ? null
      : 'no add_test(NAME ...) registration with that name';
  }
  const title = escapeRegExp(name.replaceAll('~', ' '));
  return new RegExp(`\\b(?:it|test)\\(\\s*(['"\`])${title}\\1`).test(code)
    ? null
    : 'no it()/test() with that title';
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

  // A commented-out declaration proves nothing: only live code counts.
  it('ignores declarations inside comments, in every language', () => {
    const name = 'engine_cli_smoke.version';
    expect(
      refProblem('t/CMakeLists.txt', name, `# add_test(NAME ${name} COMMAND x)\n`),
    ).not.toBeNull();
    // CMake bracket comments span lines and nest `=` levels: #[[ ... ]], #[=[ ... ]=].
    const bracketed = `#[[\nadd_test(NAME ${name} COMMAND x)\n]]\n`;
    expect(refProblem('t/CMakeLists.txt', name, bracketed)).not.toBeNull();
    const leveled = `#[==[ off\nadd_test(NAME ${name} COMMAND x) ]]\n]==]\n`;
    expect(refProblem('t/CMakeLists.txt', name, leveled)).not.toBeNull();
    expect(
      refProblem('t/CMakeLists.txt', name, `#[[ note ]]\nadd_test(NAME ${name} COMMAND x)\n`),
    ).toBeNull();
    expect(refProblem('a.cpp', 'S.T', '// TEST(S, T) {\n')).not.toBeNull();
    expect(refProblem('a.cpp', 'S.T', '/*\nTEST_F(S, T) {}\n*/\n')).not.toBeNull();
    expect(refProblem('a.cpp', 'S.T', 'TEST_F(S, T) {} // live\n')).toBeNull();
    // `#if 0` compiles the test out as surely as a comment, nested #if included.
    expect(
      refProblem('a.cpp', 'S.T', '#if 0\n#ifdef X\n#endif\nTEST(S, T) {}\n#endif\n'),
    ).not.toBeNull();
    expect(refProblem('a.cpp', 'S.T', '#if 0\nold\n#endif\nTEST(S, T) {}\n')).toBeNull();
    // The `#else` arm of an `#if 0` is the one that compiles; a nested one is not.
    expect(refProblem('a.cpp', 'S.T', '#if 0\nold\n#else\nTEST(S, T) {}\n#endif\n')).toBeNull();
    expect(
      refProblem('a.cpp', 'S.T', '#if 0\n#if X\n#else\nTEST(S, T) {}\n#endif\n#endif\n'),
    ).not.toBeNull();
    expect(
      refProblem('a.cpp', 'S.T', '#if 0\nold\n#elif 0\nTEST(S, T) {}\n#endif\n'),
    ).not.toBeNull();
    expect(refProblem('a.test.ts', 'passes~it', "// it('passes it', () => {});\n")).not.toBeNull();
    expect(refProblem('a.test.ts', 'passes~it', "  it('passes it', () => {});\n")).toBeNull();
    // A title only mentioned in a string elsewhere is not a test.
    expect(refProblem('a.test.ts', 'passes~it', "const x = 'passes it';\n")).not.toBeNull();
  });
});

describe('dz-cutover doc', () => {
  it('has a row for each of the 11 contract items', () => {
    expect([...rows.keys()]).toEqual([1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11]);
  });

  // A bare file (a guard's source, a workflow) is not a test: a row without GAP
  // must name at least one test inside a file.
  it('every row names a test or says GAP', () => {
    const bare = [...rows].filter(
      ([item, text]) =>
        !refs.some((r) => r.item === item && r.name !== undefined) && !/\bGAP\b/.test(text),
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
