import { describe, expect, it } from 'bun:test';

import { fixture } from './fixture.ts';
import { REPO_ROOT } from './git.ts';
import { sourceTree } from './source-tree.ts';
import { noSuite, suiteNames } from './suite-names.ts';

describe('the names that tests begin with', () => {
  it('are those of the CMake files, as far as their text says them', async () => {
    const { root } = await fixture({
      'CMakeLists.txt': 'add_subdirectory(tests)\n',
      'tests/CMakeLists.txt': [
        'function(ulsp_add_test name)',
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '  gtest_discover_tests(${name} DISCOVERY_TIMEOUT 30)',
        'endfunction()',
        'foreach(suite tools write)',
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '  ulsp_add_test(engine_mcp_${suite}_test SOURCES a_test.cpp)',
        'endforeach()',
        'function(replay name)',
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '  add_test(NAME engine_replay.${name} COMMAND replay)',
        'endfunction()',
        'add_test(NAME engine_cli_smoke.version COMMAND ulsp --version)',
        'add_test(smoke runner NAME)',
      ].join('\n'),
      'tests/late/CMakeLists.txt': 'ulsp_add_test(late_test SOURCES b_test.cpp)\n',
    });
    const names = suiteNames(sourceTree(root));
    // Which branch runs is not known: the suite of the first one was refused.
    const branches = await fixture({
      'CMakeLists.txt':
        'if(X)\n  set(suite a_test)\nelse()\n  set(suite b_test)\nendif()\n' +
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        'ulsp_add_test(${suite} SOURCES a.cpp)\n',
    });
    expect(suiteNames(sourceTree(branches.root)).map(({ name }) => name)).toEqual([
      'a_test',
      'b_test',
    ]);
    // The name is an argument of a function of somebody's own: nobody can tell, so nothing is refused.
    const helper = await fixture({
      'CMakeLists.txt':
        'ulsp_add_test(a_test SOURCES a.cpp)\nfunction(register name)\n' +
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '  add_test(NAME ${name} COMMAND runner)\nendfunction()\nregister(smoke)\n',
    });
    expect(noSuite('^smoke$', suiteNames(sourceTree(helper.root)))).toBeUndefined();
    expect(names).toEqual([
      { name: 'engine_mcp_tools_test', goesOn: 'tests' },
      { name: 'engine_mcp_write_test', goesOn: 'tests' },
      { name: 'engine_replay.', goesOn: 'unknown' },
      { name: 'engine_cli_smoke.version', goesOn: 'no' },
      { name: 'smoke', goesOn: 'no' },
    ]);
    const refused = [
      '^engine_mpc',
      '^(engine_mcp|engine_lsp)',
      '^engine_mcp_tools\\.',
      '^engine_mcp_tools_tests\\.',
      '^engine_cli_smoke\\.utf8',
      '^late_test',
    ];
    const found = [
      '^engine_mcp',
      '^(engine_mcp_tools_test|engine_cli_smoke)\\.',
      '^engine_mcp_tools_test\\.Tools\\.Lists$',
      '^engine_replay\\.no_file$',
      // A group that may be left out asks for nothing, with its `^` neither.
      '(^missing)?engine_cli_smoke',
      '(^engine_mcp_tools_test)?engine_cli_smoke',
      '^[]e]ngine_mcp',
      '^engine_cli_smoke\\.version$',
      '^smoke$',
      // It may stand anywhere, or begin with anything: the sources are asked, once there is a tree.
      'engine_mpc',
      '^.*mpc',
    ];
    expect(refused.filter((regex) => noSuite(regex, names) === undefined)).toEqual([]);
    expect(found.filter((regex) => noSuite(regex, names) !== undefined)).toEqual([]);
    expect(noSuite('^(engine_mcp|engine_lsp)', names)).toStartWith(
      "no suite in tests/ begins with 'engine_lsp', which '^(engine_mcp|engine_lsp)' asks for.",
    );
  });

  it('are found however the command is written: CMake reads no case in one', async () => {
    const { root } = await fixture({
      'CMakeLists.txt': 'ADD_SUBDIRECTORY(tests)\n',
      'tests/CMakeLists.txt': [
        'SET(parts read write)',
        'LIST(APPEND parts edit)',
        'ForEach(part IN LISTS parts)',
        // biome-ignore lint/suspicious/noTemplateCurlyInString: CMake's variable
        '  ULSP_ADD_TEST(${part}_test SOURCES a_test.cpp)',
        'EndForEach()',
        'ADD_TEST(NAME smoke COMMAND runner)',
      ].join('\n'),
    });
    const names = suiteNames(sourceTree(root));
    expect(names.map(({ name }) => name)).toEqual([
      'read_test',
      'write_test',
      'edit_test',
      'smoke',
    ]);
    expect(noSuite('^smoke$', names)).toBeUndefined();
  });

  it('are those of this repository: each suite with a cost is one that ran', async () => {
    const names = suiteNames(sourceTree(REPO_ROOT));
    const costs = (await Bun.file(`${REPO_ROOT}/scripts/lib/suite-costs.json`).json()) as Record<
      string,
      Record<string, number>
    >;
    const ran = Object.keys(costs.dev ?? {});
    expect(ran.length).toBeGreaterThan(200);
    // The costs keep a suite that was deleted until somebody measures them again.
    const gone = ran.filter((suite) => noSuite(`^${suite}`, names) !== undefined);
    expect(gone.length).toBeLessThan(ran.length / 20);
  });
});
