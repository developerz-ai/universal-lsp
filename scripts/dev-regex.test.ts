import { expect, it, setDefaultTimeout } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';
import { runStubbed } from './lib/stub-checkout.ts';

setDefaultTimeout(60_000);

/** A checkout with one suite in it, `a_test`, and no build tree. */
const SUITE = {
  'CMakeLists.txt': 'add_subdirectory(tests)\n',
  'tests/CMakeLists.txt': 'ulsp_add_test(a_test SOURCES a_test.cpp)\n',
};

it('bin/dev refuses a regex that no build can answer before it configures or builds', async () => {
  for (const [regex, said] of [
    ['Store\\w+', "ctest reads '\\w' in"],
    ['^(a_test|c_test)\\.', "no suite in tests/ begins with 'c_test.'"],
  ] as const)
    for (const verb of ['test', 'asan', 'tsan', 'golden']) {
      const refused = await runStubbed(['bin/dev', verb, regex], SUITE);
      expect({ verb, code: refused.code, calls: refused.calls }).toEqual({
        verb,
        code: 2,
        calls: [],
      });
      expect(refused.stderr).toContain(said);
    }
});

it('bin/dev asks the tree for every other one', async () => {
  for (const regex of ['^a_test', 'Stroe', '(^missing)?a_test', '^[]a]_test'])
    expect((await runStubbed(['bin/dev', 'test', regex], SUITE)).calls[0]).toBe(
      'cmake --preset dev',
    );
});

it('scripts/ctest.ts refuses it in each of its selections', async () => {
  for (const flag of ['-R', '-E', '-L', '-LE']) {
    const argv = ['bun', 'run', 'scripts/ctest.ts', '--preset', 'dev', flag, 'a\\d'];
    const refused = await runStubbed(argv);
    expect(refused).toMatchObject({ code: 2, calls: [] });
    expect(refused.stderr).toContain(`${flag}: ctest reads '\\d' in`);
  }
});

it('bin/dev fuzz refuses a name that is no target before it configures', async () => {
  const files: Record<string, string> = {};
  for (const part of ['analysis', 'engine/fuzz', 'graph-lite/fuzz']) {
    const path = `tests/${part}/CMakeLists.txt`;
    files[path] = await Bun.file(`${REPO_ROOT}/${path}`).text();
  }
  const refused = await runStubbed(['bin/dev', 'fuzz', 'fuzz_lod'], files);
  expect(refused).toMatchObject({ code: 2, calls: [] });
  expect(refused.stderr).toContain("no fuzz target 'fuzz_lod': fuzz_download, ");
});
