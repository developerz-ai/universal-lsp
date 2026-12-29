import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import { rmSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { type Fixture, fixture } from './lib/fixture.ts';
import { REPO_ROOT } from './lib/git.ts';
import { importClosure } from './lib/script-imports.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

const SOURCES = {
  'engine/include/engine/one.hpp': '#pragma once\n#include "engine/two.hpp"\n',
  'engine/include/engine/two.hpp': '#pragma once\ninline int two() { return 2; }\n',
  'engine/src/a.cpp': '#include "engine/one.hpp"\nint a() { return two(); }\n',
  'engine/include/engine/b.hpp': '#pragma once\nint b();\n',
  'engine/src/b.cpp': '#include <dep.hpp>\n#include "engine/b.hpp"\nint b() { return dep(DEP); }\n',
  'engine/src/c_win.cpp': '#error "another system\'s"\n',
  'tests/fixtures/sample.cpp': 'int broken(\n',
};

/** A repository whose main checkout was built and whose worktree never was, and the compiler itself. */
describe.skipIf(Bun.which('c++') === null || process.platform === 'win32')('bin/dev parse', () => {
  let fx: Fixture;
  let here: string;
  const git = async (...args: string[]) => {
    const as = ['-c', 'user.name=t', '-c', 'user.email=t@example.invalid', '-c', 'gc.auto=0'];
    const done = await run(['git', ...as, ...args], fx.root);
    if (done.code !== 0) throw new Error(`git ${args.join(' ')}: ${done.stderr}`);
  };
  const write = (path: string, text: string) => Bun.write(`${here}/${path}`, text);
  const parse = async (...args: string[]) => {
    const done = await run(['bun', 'scripts/parse.ts', ...args], here, {
      ...process.env,
      BIN_DEV_CWD: `${here}/engine`,
    });
    return { code: done.code, said: done.stdout + done.stderr };
  };

  beforeEach(async () => {
    const scripts = (await importClosure(REPO_ROOT, ['scripts/parse.ts'])).map(
      async (path) => [path, await Bun.file(`${REPO_ROOT}/${path}`).text()] as const,
    );
    fx = await fixture({
      ...Object.fromEntries(await Promise.all(scripts)),
      ...SOURCES,
      '.gitignore': '/build/\n/.claude/worktrees/\n',
      'build/deps/dep.hpp': '#pragma once\ninline int dep(int x) { return x; }\n',
    });
    // As the dev build writes it: a precompiled header that is not there, and an object to make.
    const entry = (file: string, flags: string) => ({
      directory: `${fx.root}/build/dev`,
      file: `${fx.root}/${file}`,
      command:
        `c++ ${flags} -Wall -Werror -Winvalid-pch -include ${fx.root}/build/dev/cmake_pch.hxx ` +
        `-MD -MT x.o -MF x.o.d -o x.o -c ${fx.root}/${file}`,
    });
    const database = [
      entry('engine/src/a.cpp', `-I${fx.root}/engine/include`),
      entry(
        'engine/src/b.cpp',
        `-DDEP=1 -I${fx.root}/engine/include -isystem ${fx.root}/build/deps`,
      ),
    ];
    await Bun.write(`${fx.root}/build/dev/compile_commands.json`, JSON.stringify(database));
    await git('init', '-q', '-b', 'main');
    await git('add', '-A');
    await git('commit', '-q', '-m', 'base');
    await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
    await git('worktree', 'add', '-q', '-b', 'work', '.claude/worktrees/work');
    here = `${fx.root}/.claude/worktrees/work`;
  });
  afterEach(() => fx.dispose());

  it('reads a changed header through a source that includes it, as both are in this worktree', async () => {
    expect((await parse()).said).toContain('nothing to parse');
    await write('engine/include/engine/two.hpp', '#pragma once\ninline int two() { return 3; }\n');
    const good = await parse();
    expect(good).toMatchObject({ code: 0 });
    expect(good.said).toContain('with the flags of ../../../build/dev');
    expect(good.said).toContain('two.hpp through engine/src/a.cpp; 0 other source(s)');

    await write('engine/include/engine/two.hpp', '#pragma once\ninline int zwei() { return 2; }\n');
    const bad = await parse();
    expect(bad).toMatchObject({ code: 1 });
    expect(bad.said).toContain('\nengine/src/a.cpp:2:');
    // Neither tree has a file more than before.
    const status = await run(['git', 'status', '--porcelain', '--ignored'], here);
    expect(status.stdout).toBe(' M engine/include/engine/two.hpp\n');
    expect((await run(['ls', `${fx.root}/build/dev`])).stdout).toBe('compile_commands.json\n');
  });

  it('reads the source of a changed header, also when another changed one includes it', async () => {
    await write('engine/include/engine/b.hpp', '#pragma once\nlong b();\n');
    await write('engine/src/c.cpp', '#include "engine/b.hpp"\nlong c() { return b(); }\n');
    const done = await parse();
    expect(done).toMatchObject({ code: 1 });
    expect(done.said).toContain('\nengine/src/b.cpp:3:');
    expect(done.said).toMatch(/✖ {2}engine\/include\/engine\/b\.hpp through engine\/src\/b\.cpp/);
  });

  it.skipIf(Bun.which('clang++') === null || process.platform === 'darwin')(
    'has clang read it too, which builds what is released',
    async () => {
      await write('engine/src/c.cpp', '#ifdef __clang__\nint broken(\n#endif\nint c();\n');
      const done = await parse();
      expect(done).toMatchObject({ code: 1 });
      expect(done.said).toMatch(/✖ {2}engine\/src\/c\.cpp .*refused by clang/);
      expect(done.said).toContain('\nengine/src/c.cpp:2:');
    },
  );

  it('reads a new source with what its neighbours include and define', async () => {
    const text =
      '#include <dep.hpp>\n#include "engine/one.hpp"\nint c() { return dep(DEP) + two(); }\n';
    await write('engine/src/c.cpp', text);
    const done = await parse();
    expect(done).toMatchObject({ code: 0 });
    expect(done.said).toContain('engine/src/c.cpp');
    expect(done.said).toContain('with the flags of its directory');
  });

  it('reads what still includes a header that is gone', async () => {
    rmSync(`${here}/engine/include/engine/two.hpp`);
    const broken = await parse();
    expect(broken).toMatchObject({ code: 1 });
    expect(broken.said).toMatch(/two\.hpp is gone, and engine\/src\/a\.cpp includes it/);

    await write('engine/include/engine/one.hpp', '#pragma once\ninline int two() { return 2; }\n');
    const whole = await parse();
    expect(whole).toMatchObject({ code: 0 });
    expect(whole.said).toContain('two.hpp is gone, and nothing includes it');

    await write('engine/src/c_win.cpp', '#include "engine/two.hpp"\n');
    expect((await parse()).said).toContain(
      'two.hpp: gone, and no source of the dev build reads engine/src/c_win.cpp',
    );
  });

  it('reads a source that ends in .cc as one in .cpp', async () => {
    await write('engine/src/c.cc', '#include "engine/one.hpp"\nint c() { return zwei(); }\n');
    const done = await parse();
    expect(done).toMatchObject({ code: 1 });
    expect(done.said).toContain('\nengine/src/c.cc:2:');
  });

  it('names what the dev build does not compile, and reads it when it is asked for', async () => {
    for (const file of ['engine/src/c_win.cpp', 'tests/fixtures/sample.cpp'] as const)
      await write(file, `${SOURCES[file]}\n`);
    await write('tests/fixtures/new.cpp', 'int broken(\n');
    await write('engine/include/engine/unused.hpp', '#pragma once\nint unused();\n');
    const done = await parse();
    expect(done).toMatchObject({ code: 0 });
    for (const line of [
      'engine/src/c_win.cpp: the dev build does not compile it',
      'tests/fixtures/sample.cpp: the dev build does not compile it',
      'tests/fixtures/new.cpp: the dev build compiles nothing beside it',
      'engine/include/engine/unused.hpp: no source of the dev build includes it',
    ])
      expect(done.said).toContain(line);
    expect(await parse('src/c_win.cpp')).toMatchObject({ code: 1 });
    // By itself, and `#pragma once` is no error in it.
    expect(await parse('include/engine/unused.hpp')).toMatchObject({ code: 0 });
  });

  it('says what makes a compile database where no checkout has one, and refuses what is no source', async () => {
    rmSync(`${fx.root}/build`, { recursive: true });
    const none = await parse('src/a.cpp');
    expect(none).toMatchObject({ code: 1 });
    expect(none.said).toContain('Fix: cmake --preset dev');
    expect(await parse('src/typo.cpp')).toMatchObject({ code: 2 });
    expect(await parse('../.gitignore')).toMatchObject({ code: 2 });
  });
});
