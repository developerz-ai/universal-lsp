import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run, stripComments } from './no-subprocess.ts';

describe('no-subprocess', () => {
  it('flags every spawn shape, one finding per call, with its line', async () => {
    const fx = await fixture({
      'engine/src/a.cpp': [
        'pid_t p = fork();',
        'execvp(argv[0], argv);',
        'posix_spawnp(&pid, "git", nullptr, nullptr, argv, env);',
        'FILE* f = popen("git ls-files", "r");',
        'std::system("ls");',
        'CreateProcessW(nullptr, cmd, nullptr, nullptr, FALSE, 0, nullptr, nullptr, &si, &pi);',
        'execl("/bin/sh", "sh", nullptr);',
        'vfork();',
      ].join('\n'),
      'analysis/src/b.cpp': 'int r = system("x");\n',
      'daemon/main.cpp': 'ShellExecuteW(0, 0, 0, 0, 0, 0);\n',
      'cli/main.hpp': 'auto f = _popen("x", "r");\n',
    });
    const findings = await run(fx.root);
    const where = findings.map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(
      [
        'engine/src/a.cpp:1',
        'engine/src/a.cpp:2',
        'engine/src/a.cpp:3',
        'engine/src/a.cpp:4',
        'engine/src/a.cpp:5',
        'engine/src/a.cpp:6',
        'engine/src/a.cpp:7',
        'engine/src/a.cpp:8',
        'analysis/src/b.cpp:1',
        'daemon/main.cpp:1',
        'cli/main.hpp:1',
      ].sort(),
    );
    expect(findings[0]?.message).toContain('ADR 0003');
    fx.dispose();
  });

  it('passes look-alikes: error categories, members, prose in comments, other trees', async () => {
    const fx = await fixture({
      'engine/src/ok.cpp': [
        'auto& cat = std::system_category();',
        'namespace fs = std::filesystem;',
        'pool.system(1); obj->system(2);',
        'int forks(); bool is_exec(); int my_fork(int);',
        '// never fork() or popen() here',
        '/* no execvp(',
        '   and no system( either */ int x = 1;',
      ].join('\n'),
      'graph-lite/src/elsewhere.cpp': 'fork();\n',
      'scripts/tool.ts': 'spawn("git");\n',
    });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('keeps line numbers when stripping comments', () => {
    expect(stripComments('a /* b\nc */ d\n// e\nf')).toEqual(['a  ', ' d', '', 'f']);
  });

  it('reads past a comment marker inside a literal', () => {
    expect(
      stripComments('auto u = "https://x"; fork();\nchar c = \'/\'; /* x */ vfork();'),
    ).toEqual(['auto u = "https://x"; fork();', "char c = '/';   vfork();"]);
    expect(stripComments('auto r = R"(a // b)"; fork();\nauto n = 1\'000; // x')).toEqual([
      'auto r = R"(a // b)"; fork();',
      "auto n = 1'000; ",
    ]);
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});
