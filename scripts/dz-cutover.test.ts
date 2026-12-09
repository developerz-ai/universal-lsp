import { describe, expect, it } from 'bun:test';
import { existsSync } from 'node:fs';

import { inventoryProblems } from './dz-cutover-inventory.ts';
import { CUTOVER_DOC, cutoverRows, referencesIn } from './lib/dz-cutover.ts';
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
const rows = cutoverRows(await Bun.file(`${REPO_ROOT}/${CUTOVER_DOC}`).text());
const refs = [...rows.entries()].flatMap(([item, text]) => referencesIn(item, text));

const blank = (token: string) => token.replace(/[^\r\n]/g, ' ');

/** Mask comments and literals without moving the source offsets. */
function tokens(path: string, src: string, includeCommentsOnly = false): string {
  const pattern = path.endsWith('CMakeLists.txt')
    ? /(#?\[(=*)\[[\s\S]*?\]\2\]|"(?:\\[\s\S]|[^"\\])*"|#[^\n]*)/g
    : /(\/\*[\s\S]*?\*\/|\/\/[^\n]*|R"([^\s()\\]{0,16})\([\s\S]*?\)\2"|"(?:\\[\s\S]|[^"\\])*"|'(?:\\[\s\S]|[^'\\])*'|`(?:\\[\s\S]|[^`\\])*`)/g;
  return src.replace(pattern, (token) =>
    !includeCommentsOnly ||
    token.startsWith('//') ||
    token.startsWith('/*') ||
    token.startsWith('#')
      ? blank(token)
      : token,
  );
}

/**
 * Drop statically inactive arms. Conditions other than literal 0/1 can
 * vary by build, so keep all their possible branches.
 */
function withoutInactiveArms(src: string): string {
  const out: string[] = [];
  const stack: Array<{ active: boolean; parent: boolean; selected: boolean }> = [];
  for (const line of src.split('\n')) {
    const directive = /^\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b(.*)$/.exec(line);
    const current = stack.at(-1);
    if (!directive) {
      if (current?.active !== false) out.push(line);
      continue;
    }
    let cond = directive[2]?.trim();
    while (cond?.startsWith('(') && cond.endsWith(')')) cond = cond.slice(1, -1).trim();
    cond = /^([01])[uUlL]*$/.exec(cond ?? '')?.[1];
    switch (directive[1]) {
      case 'if':
      case 'ifdef':
      case 'ifndef': {
        const parent = current?.active ?? true;
        stack.push({ active: parent && cond !== '0', parent, selected: cond === '1' });
        break;
      }
      case 'elif':
      case 'else':
        if (current) {
          current.active = current.parent && !current.selected && cond !== '0';
          current.selected ||= cond === '1' || directive[1] === 'else';
        }
        break;
      case 'endif':
        stack.pop();
        break;
    }
  }
  return out.join('\n');
}

/** Mask skipped Bun suites in code whose comments and literals are already blank. */
function withoutSkippedSuites(code: string): string {
  const starts = /\bdescribe\s*\.\s*skip\s*\(/g;
  let from = 0;
  let out = '';
  for (let suite = starts.exec(code); suite !== null; suite = starts.exec(code)) {
    let depth = 1;
    let end = starts.lastIndex;
    for (; end < code.length && depth > 0; ++end) {
      if (code[end] === '(') ++depth;
      if (code[end] === ')') --depth;
    }
    out += code.slice(from, suite.index) + blank(code.slice(suite.index, end));
    from = end;
    starts.lastIndex = end;
  }
  return out + code.slice(from);
}

const escapeRegExp = (text: string) => text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/**
 * Why `name` is not declared in `src` (the file at `path`), or null when it is:
 * a gtest `Suite.Name` in a .cpp, an `add_test(NAME <name>` CTest registration
 * in a CMakeLists.txt, an `it(...)`/`test(...)` title (`~` = space) elsewhere.
 * Only live code counts.
 */
function refProblem(path: string, name: string, src: string): string | null {
  const masked = tokens(path, src);
  const code = path.endsWith('.cpp') ? withoutInactiveArms(masked) : masked;
  if (path.endsWith('.cpp')) {
    const [suite, test, extra] = name.split('.');
    if (!suite || !test || extra !== undefined) return 'expected exactly Suite.Name';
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
  if (!path.endsWith('.ts')) return 'unsupported named test reference';
  const title = escapeRegExp(name.replaceAll('~', ' '));
  const argumentsText = tokens(path, src, true);
  const firstArg = new RegExp(`^\\s*(['"\`])${title}\\1(?=\\s*[,)])`);
  const registered = [...withoutSkippedSuites(code).matchAll(/\b(?:it|test)\s*\(/g)].some((call) =>
    firstArg.test(argumentsText.slice(call.index + call[0].length)),
  );
  return registered ? null : 'no it()/test() with that title';
}

describe('reference checks', () => {
  it('does not count registration text inside ordinary strings', () => {
    expect(
      refProblem('a.cpp', 'S.T', 'const auto fixture = R"abc(TEST(S, T) {})abc";'),
    ).not.toBeNull();
    expect(
      refProblem('a.ts', 'mapped~test', 'const fixture = "it(\'mapped test\')";'),
    ).not.toBeNull();
    expect(
      refProblem('CMakeLists.txt', 'mapped', 'set(fixture [[add_test(NAME mapped COMMAND true)]])'),
    ).not.toBeNull();
  });

  it('drops arms with parenthesized literal conditions', () => {
    expect(refProblem('a.cpp', 'S.T', '#if (( 0 ))\nTEST(S, T) {}\n#endif\n')).not.toBeNull();
    expect(refProblem('a.cpp', 'S.T', '#if 0U\nTEST(S, T) {}\n#endif\n')).not.toBeNull();
    expect(refProblem('a.cpp', 'S.T', '#if (1)\n#else\nTEST(S, T) {}\n#endif\n')).not.toBeNull();
  });

  it('rejects direct and nested registrations in skipped Bun suites', () => {
    const src = [
      "describe.skip('disabled (suite)', () => {",
      "  describe('nested', () => it('mapped test', () => {}));",
      '});',
    ].join('\n');
    expect(refProblem('a.test.ts', 'mapped~test', src)).not.toBeNull();
    expect(
      refProblem('a.test.ts', 'mapped~test', `${src}\nit('mapped test', () => {});`),
    ).toBeNull();
  });

  it('requires a CMake mapping in the configured CTest inventory', () => {
    const doc = '## Contract\n| 1 | `tests/CMakeLists.txt::mapped.test` |';
    const backtraceGraph = { files: ['tests/CMakeLists.txt'], nodes: [{ file: 0 }] };
    expect(inventoryProblems(doc, { backtraceGraph, tests: [] }, '/repo')).toHaveLength(1);
    expect(
      inventoryProblems(
        doc,
        { backtraceGraph, tests: [{ name: 'mapped.test', backtrace: 0 }] },
        '/repo',
      ),
    ).toEqual([]);
  });

  it('requires configured enabled gtests as well as source declarations', () => {
    const doc = '## Contract\n| 1 | `tests/example.cpp::S.T` |';
    const backtraceGraph = { files: [], nodes: [] };
    const test = {
      name: 'fixture.S.T',
      backtrace: null,
      command: ['/build/fixture', '--gtest_filter=S.T'],
    };
    expect(inventoryProblems(doc, { backtraceGraph, tests: [] }, '/repo')).toHaveLength(1);
    const compiled = new Map([['/build/fixture', new Set(['tests/example.cpp'])]]);
    expect(inventoryProblems(doc, { backtraceGraph, tests: [test] }, '/repo', compiled)).toEqual(
      [],
    );
    expect(
      inventoryProblems(
        doc,
        { backtraceGraph, tests: [{ ...test, command: ['/build/fixture'] }] },
        '/repo',
        compiled,
      ),
    ).toHaveLength(1);
    expect(
      inventoryProblems(
        doc,
        { backtraceGraph, tests: [{ ...test, properties: [{ name: 'DISABLED', value: true }] }] },
        '/repo',
        compiled,
      ),
    ).toHaveLength(1);
  });

  it('rejects the same gtest name from an executable built without the mapped source', () => {
    const doc = '## Contract\n| 1 | `tests/example.cpp::S.T` |';
    const test = {
      name: 'elsewhere.S.T',
      backtrace: null,
      command: ['/repo/build/dev/tests/elsewhere', '--gtest_filter=S.T'],
    };
    const inventory = { backtraceGraph: { files: [], nodes: [] }, tests: [test] };
    const compiled = new Map([
      ['/repo/build/dev/tests/mapped', new Set(['tests/example.cpp'])],
      ['/repo/build/dev/tests/elsewhere', new Set(['tests/elsewhere.cpp'])],
    ]);
    expect(inventoryProblems(doc, inventory, '/repo', compiled)).toHaveLength(1);
    expect(
      inventoryProblems(
        doc,
        {
          ...inventory,
          tests: [
            {
              ...test,
              name: 'mapped.S.T',
              command: ['/repo/build/dev/tests/mapped', '--gtest_filter=S.T'],
            },
          ],
        },
        '/repo',
        compiled,
      ),
    ).toEqual([]);
  });

  it('requires an enabled mapped CTest', () => {
    const doc = '## Contract\n| 1 | `tests/CMakeLists.txt::mapped` |';
    const backtraceGraph = { files: ['tests/CMakeLists.txt'], nodes: [{ file: 0 }] };
    const test = { name: 'mapped', backtrace: 0, properties: [{ name: 'DISABLED', value: true }] };
    expect(inventoryProblems(doc, { backtraceGraph, tests: [test] }, '/repo')).toHaveLength(1);
  });

  it('rejects a title that is only the prefix of the first argument', () => {
    expect(
      refProblem('a.test.ts', 'mapped~test', "it('mapped test' + ' renamed', fn);"),
    ).not.toBeNull();
  });

  it('a CTest reference must be registered by add_test(NAME ...) in that file', () => {
    const cmake = 'add_test(NAME engine_cli_smoke.version COMMAND ulsp --version)\n';
    expect(refProblem('t/CMakeLists.txt', 'engine_cli_smoke.version', cmake)).toBeNull();
    // Named in a comment or another command is not a registration.
    expect(
      refProblem('t/CMakeLists.txt', 'engine_cli_smoke.version', '# engine_cli_smoke.version\n'),
    ).not.toBeNull();
    expect(refProblem('t/CMakeLists.txt', 'engine_cli_smoke.ver', cmake)).not.toBeNull();
  });

  it('checks unsupported named references instead of dropping them', () => {
    const [ref] = referencesIn(1, '`stdio` `tests/engine/smoke.cxx::ServeSmoke.Starts`');
    expect(ref).toEqual({ item: 1, path: 'tests/engine/smoke.cxx', name: 'ServeSmoke.Starts' });
    expect(refProblem('a.cxx', 'S.T', 'TEST(S, T) {}')).toContain('unsupported');
  });

  it('requires exactly the gtest suite and name', () => {
    expect(refProblem('a.cpp', 'S.T.typo', 'TEST(S, T) {}')).not.toBeNull();
  });

  it('ignores the else arm after a certain elif branch', () => {
    const src = '#if 0\n#elif 1\nTEST(S, Selected) {}\n#else\nTEST(S, Inactive) {}\n#endif\n';
    expect(refProblem('a.cpp', 'S.Selected', src)).toBeNull();
    expect(refProblem('a.cpp', 'S.Inactive', src)).not.toBeNull();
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
      if (name === undefined) continue;
      const problem = refProblem(path, name, await Bun.file(`${REPO_ROOT}/${path}`).text());
      if (problem) missing.push(`${label} (${problem})`);
    }
    expect(missing).toEqual([]);
  });
});
