import { afterEach, beforeEach, describe, expect, it, setDefaultTimeout } from 'bun:test';
import {
  chmodSync,
  cpSync,
  existsSync,
  mkdirSync,
  readdirSync,
  readFileSync,
  rmSync,
  symlinkSync,
  utimesSync,
  writeFileSync,
} from 'node:fs';
import { join } from 'node:path';
import { takeTurn } from './lib/build-turn.ts';
import { LOG_HEAD } from './lib/check-log.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';
import { suitesOf } from './lib/suites.ts';
import { HELD_ENV, lockTree } from './lib/tree-lock.ts';

setDefaultTimeout(60_000);

/** What takeTurn() says of the machine that these run on, whatever the command is. */
const BUSY = /^! {2}this machine is busy: .*\n(?: {3}Not here, and now: .*\n)?/m;

/**
 * bin/dev and bin/check themselves, in a copy of this checkout that has never been
 * built, with a cmake and a ctest that record how they were called. The stub cmake
 * configures as the real one does: it leaves a build.ninja and a compile database. The stub
 * ctest lists one test, the program `suite`.
 */
describe('a fresh checkout', () => {
  let root: string;
  beforeEach(() => {
    root = scratchDir('ulsp-dev-').dir;
    for (const path of ['bin', 'scripts', 'CMakePresets.json', 'package.json', 'biome.json'])
      cpSync(`${REPO_ROOT}/${path}`, join(root, path), { recursive: true });
    for (const path of ['node_modules', 'third_party', 'plugins', 'docs'])
      symlinkSync(`${REPO_ROOT}/${path}`, join(root, path));
    write('tests/a_test.cpp', '#include "fixture.hpp"\nTEST(Store, Adds) {}\n');
    write('tests/b_test.cpp', 'TEST(Pool, Stops) {}\n');
    write('tests/fixture.hpp', 'std::getenv("ULSP_UPDATE_GOLDEN");\n');
    write('tests/golden/same.txt', 'same\n');
    write('tests/golden/moves.txt', 'old\n');
    const database = ['a', 'b'].map((name) => ({
      directory: `${root}/build/dev`,
      file: `${root}/tests/${name}_test.cpp`,
      output: `tests/CMakeFiles/${name}_test.dir/${name}_test.cpp.o`,
    }));
    stub(
      'cmake',
      `case "$1" in --preset)
         mkdir -p "${root}/build/$2/tests"; : > "${root}/build/$2/build.ninja"
         echo '${JSON.stringify(database)}' > "${root}/build/$2/compile_commands.json" ;;
       esac`,
    );
    const tests = [{ name: 'suite', command: [join(root, 'stubs/suite')] }];
    stub('ctest', `echo '${JSON.stringify({ tests })}'`);
    stub('suite', `[ -n "$ULSP_UPDATE_GOLDEN" ] && echo new > "${root}/tests/golden/moves.txt"; :`);
  });
  afterEach(() => rmSync(root, { recursive: true, force: true }));

  const write = (path: string, text: string) => {
    mkdirSync(join(root, path, '..'), { recursive: true });
    writeFileSync(join(root, path), text);
  };
  /** What tells a build tree: the cache CMake wrote for it. */
  const configured = (name: string) =>
    write(
      `build/${name}/CMakeCache.txt`,
      `# This is the CMakeCache file.\n# For build in directory: ${root}/build/${name}\n`,
    );
  /** A program that records its arguments and the levels it was given, then runs `body`. */
  const stub = (name: string, body: string) => {
    const record = `${name} $* [$CTEST_PARALLEL_LEVEL $CMAKE_BUILD_PARALLEL_LEVEL]`;
    write(`stubs/${name}`, `#!/bin/sh\necho "${record}" >> "${root}/calls"\n${body}\n`);
    chmodSync(join(root, 'stubs', name), 0o755);
  };
  async function command(argv: string[], env: Record<string, string> = {}) {
    rmSync(join(root, 'calls'), { force: true });
    const clean = Object.fromEntries(
      Object.entries(process.env).filter(
        ([key]) => !/_PARALLEL_LEVEL$|^ULSP_|^CPM_|^XDG_CACHE/.test(key),
      ),
    );
    const result = await run(argv, root, {
      ...clean,
      [HELD_ENV]: '',
      ULSP_MEMORY_BUDGET_MIB: '1536',
      CI: '',
      ...env,
      PATH: `${root}/stubs:${process.env.PATH}`,
    });
    const calls = existsSync(join(root, 'calls'))
      ? readFileSync(join(root, 'calls'), 'utf8').trim().split('\n')
      : [];
    const stderr = result.stderr.replace(BUSY, '');
    return {
      ...result,
      stderr,
      calls: calls.map((call) => call.replace(/ \[.*/, '')),
      levels: calls,
    };
  }

  it('lists its commands when it is given none, and builds nothing', async () => {
    const bare = await command(['bin/dev']);
    expect(bare).toMatchObject({ code: 0, calls: [] });
    expect(bare.stdout).toContain('bin/dev build [preset]');
  });

  it('gives ninja only what a command asks for: a load limit starves it on a busy machine', async () => {
    for (const [argv, ninja] of [
      [['tidy'], ' --target ulsp_generated'],
      [['build'], ''],
      [['test', 'Store'], ' --target a_test'],
    ] as const) {
      const builds = (await command(['bin/dev', ...argv])).calls.filter((c) =>
        c.startsWith('cmake --build'),
      );
      expect({ argv, last: builds.at(-1) }).toEqual({
        argv,
        last: `cmake --build --preset dev${ninja} -- --quiet -k 20`,
      });
    }
  });

  it('names every error of a build on a runner, whose minutes nobody waits for', async () => {
    const { calls } = await command(['bin/dev', 'build'], { CI: 'true' });
    expect(calls.at(-1)).toBe('cmake --build --preset dev -- --quiet -k 0');
  });

  it('configures before the first test run, and builds only what the regex selects', async () => {
    const first = await command(['bin/dev', 'test', 'Store']);
    expect(first).toMatchObject({ code: 0, stderr: '' });
    expect(first.calls).toEqual([
      'cmake --preset dev',
      'cmake --build --preset dev --target build.ninja',
      'cmake --build --preset dev --target a_test -- --quiet -k 20',
      'ctest --preset dev -R Store --show-only=json-v1',
      'suite ',
    ]);
    const second = await command(['bin/dev', 'test']);
    expect(second.calls).toEqual([
      'cmake --build --preset dev -- --quiet -k 20',
      'ctest --preset dev --show-only=json-v1',
      'suite ',
    ]);
    // Ninja re-runs cmake for every file cmake read, and cmake does not report this one.
    const later = new Date(Date.now() + 60_000);
    utimesSync(join(root, 'CMakePresets.json'), later, later);
    expect((await command(['bin/dev', 'test'])).calls[0]).toBe('cmake --preset dev');
  });

  it('fails a regex that names no test, without building', async () => {
    const typo = await command(['bin/dev', 'test', 'Stroe']);
    expect(typo.code).toBe(1);
    expect(typo.stderr).toContain("no test in tests/ matches 'Stroe'");
    expect(typo.calls).toHaveLength(2);
  });

  it('hands on the exit code of a failed configure, build or test', async () => {
    stub('suite', 'echo why; exit 8');
    const red = await command(['bin/dev', 'test']);
    expect(red.code).toBe(1);
    expect(red.stderr).toContain('✖  test suite: exit 8\n   why\n');
    // Built again and run by name: this one is no suite of the compile database.
    write('build/dev/tests/CTestTestfile.cmake', 'add_test([=[suite]=] "suite")\n');
    const again = await command(['bin/dev', 'test', '--rerun-failed']);
    expect(again.calls).toEqual([
      'cmake --build --preset dev --target build.ninja',
      'cmake --build --preset dev -- --quiet -k 20',
      'ctest --preset dev --show-only=json-v1',
      'suite ',
    ]);
    expect(again.stdout).toContain('suite is not a gtest suite');
    stub('suite', ':');
    expect((await command(['bin/dev', 'test', '--rerun-failed'])).code).toBe(0);
    const none = await command(['bin/dev', 'test', '--rerun-failed']);
    expect(none).toMatchObject({ code: 0, calls: [] });
    expect(none.stdout).toContain('nothing to run again');
    stub('cmake', 'echo "CMake Error: why"; exit 3');
    const failed = await command(['bin/dev', 'build']);
    expect(failed).toMatchObject({ code: 3, calls: ['cmake --preset dev'] });
    expect(failed.stderr).toContain('CMake Error: why');
  });

  it('golden runs every suite that writes expectations, and lists the files it changed', async () => {
    await run(['git', 'init', '-q'], root);
    const golden = await command(['bin/dev', 'golden']);
    expect(golden).toMatchObject({ code: 0, stderr: '' });
    expect(golden.calls.slice(-3)).toEqual([
      'cmake --build --preset dev --target a_test -- --quiet -k 20',
      'ctest --preset dev -R ^(a_test)\\. --show-only=json-v1',
      'suite ',
    ]);
    expect(golden.stdout).toContain('1 file(s) changed under tests/ and docs/');
    expect(golden.stdout).toContain('   tests/golden/moves.txt\n');
    expect(golden.stdout).not.toContain('same.txt');
    expect((await command(['bin/dev', 'golden'])).stdout).toContain('nothing changed');
  });

  it('golden formats a page it wrote: the padding of a table is no change', async () => {
    await run(['git', 'init', '-q'], root);
    rmSync(join(root, 'docs')); // the link to ours
    const table = '| a    | b   |\n| ---- | --- |\n| long | c   |\n';
    write('docs/page.md', table);
    const prints = (text: string) =>
      stub('suite', `printf '${text.replaceAll('\n', '\\n')}' > "${root}/docs/page.md"`);
    prints('| a | b |\n| - | - |\n| long | c |\n');
    const same = await command(['bin/dev', 'golden']);
    expect(same).toMatchObject({ code: 0, stderr: '' });
    expect(same.stdout).toContain('nothing changed');
    expect(readFileSync(join(root, 'docs/page.md'), 'utf8')).toBe(table);
    prints('| a | b |\n| - | - |\n| long | d |\n');
    expect((await command(['bin/dev', 'golden'])).stdout).toContain('   docs/page.md\n');
  });

  it('hands the worker plan to cmake and the tests, what the caller set kept one by one', async () => {
    const levels = async (env: Record<string, string>) =>
      [...new Set((await command(['bin/dev', 'asan'], env)).levels)].map(
        (call) => /\[(.*)\]/.exec(call)?.[1],
      );
    expect(new Set(await levels({}))).toEqual(new Set(['1 1']));
    expect(new Set(await levels({ CTEST_PARALLEL_LEVEL: '7' }))).toEqual(new Set(['7 1']));
    expect(new Set(await levels({ CMAKE_BUILD_PARALLEL_LEVEL: '9' }))).toEqual(new Set(['1 9']));
  });

  it('stops on a memory budget it cannot read instead of falling back to every core', async () => {
    const result = await command(['bin/dev', 'asan'], { ULSP_MEMORY_BUDGET_MIB: '8G' });
    expect(result.code).not.toBe(0);
    expect(result.stderr).toContain("ULSP_MEMORY_BUDGET_MIB='8G'");
    expect(result.calls).toEqual([]);
  });

  it('clean leaves a tree alone until whoever builds in it is done', async () => {
    configured('dev');
    const inherited = process.env[HELD_ENV];
    const held = await lockTree('dev', 'bin/dev build', root);
    const cleaned = command(['bin/dev', 'clean']);
    expect(await Promise.race([cleaned, Bun.sleep(1500)])).toBeUndefined();
    expect(existsSync(join(root, 'build/dev'))).toBe(true);
    held[Symbol.dispose]();
    process.env[HELD_ENV] = inherited ?? '';
    expect(await cleaned).toMatchObject({ code: 0 });
    expect(existsSync(join(root, 'build/dev'))).toBe(false);
  });

  /** Run `argv` while `tree` is held, and `meanwhile` once it says that it waits. */
  async function whileHeld(tree: string, argv: string[], meanwhile: () => void) {
    const inherited = process.env[HELD_ENV];
    const held = await lockTree(tree, 'bin/dev build', root);
    const said = join(root, 'said');
    writeFileSync(said, '');
    const waiter = Bun.spawn(['sh', '-c', `exec "$@" > "${said}" 2>&1`, 'sh', ...argv], {
      cwd: root,
      env: { ...process.env, [HELD_ENV]: '' },
    });
    try {
      while (!readFileSync(said, 'utf8').includes('Waiting')) {
        expect(waiter.exitCode).toBeNull(); // Else it never waited.
        await Bun.sleep(20);
      }
      meanwhile();
    } finally {
      held[Symbol.dispose]();
      process.env[HELD_ENV] = inherited ?? '';
      await waiter.exited;
    }
    return { code: waiter.exitCode, said: readFileSync(said, 'utf8') };
  }

  it('clean --all leaves a tree that was configured while it waited', async () => {
    configured('asan');
    const cleaned = await whileHeld('asan', ['bin/dev', 'clean', '--all'], () => configured('dev'));
    expect(cleaned).toMatchObject({ code: 0 });
    expect(existsSync(join(root, 'build/asan'))).toBe(false);
    expect(existsSync(join(root, 'build/dev/CMakeCache.txt'))).toBe(true);

    rmSync(join(root, 'build/dev'), { recursive: true });
    expect(await command(['bin/dev', 'clean', '--all'])).toMatchObject({ code: 0 });
    expect(existsSync(join(root, 'build'))).toBe(false);
    expect(await command(['bin/dev', 'clean', '--all'])).toMatchObject({ code: 0 });
  });

  it('nothing cleans a tree while a command still reads it, the last program included', async () => {
    const go = join(root, 'go');
    const slow =
      `: > "${root}/reading"; while [ ! -e "${go}" ]; do sleep 0.05; done; ` +
      `test -e "${root}/build/dev/build.ninja"`;
    stub('suite', slow);
    for (const argv of [['test'], ['run', 'tool', 'secret-token']]) {
      configured('dev');
      write('build/dev/build.ninja', '');
      write('build/dev/.ninja_log', `1\t2\t${Date.now() * 1e6}\ttool\tabc\n`);
      write('build/dev/tool', `#!/bin/sh\n${slow}\n`);
      chmodSync(join(root, 'build/dev/tool'), 0o755);
      const reader = command(['bin/dev', ...argv]);
      while (!existsSync(join(root, 'reading'))) await Bun.sleep(20);
      const record = readFileSync(join(root, 'tmp/locks/dev.lock'), 'utf8');
      expect(record).toEndWith(` bin/dev ${argv[0]}\n`);
      const cleaned = command(['bin/dev', 'clean']);
      expect(await Promise.race([cleaned, Bun.sleep(1500)])).toBeUndefined();
      writeFileSync(go, '');
      expect({ argv, code: (await reader).code }).toEqual({ argv, code: 0 });
      expect(await cleaned).toMatchObject({ code: 0 });
      expect(existsSync(join(root, 'build/dev'))).toBe(false);
      rmSync(go);
      rmSync(join(root, 'reading'));
    }
  });

  it('clean --stale keeps a tree that was built while it waited', async () => {
    configured('dev');
    write('build/dev/.ninja_log', 'x');
    const old = new Date(Date.now() - 9 * 24 * 3600 * 1000);
    for (const file of ['CMakeCache.txt', '.ninja_log'])
      utimesSync(join(root, 'build/dev', file), old, old);
    write('build/.removing-asan-7/a.o', 'x');
    // Two gate logs: one is old, and nobody has to read the other to know that it is not.
    const logs = ['2026-12-01T10-11-12-345Z-1.log', '2026-12-12T10-11-12-345Z-2.log'];
    for (const log of logs) write(`tmp/check/${log}`, LOG_HEAD);
    utimesSync(join(root, 'tmp/check', logs[0] as string), old, old);
    chmodSync(join(root, 'tmp/check', logs[1] as string), 0);
    const cleaned = await whileHeld('dev', ['bin/dev', 'clean', '--stale'], () =>
      write('build/dev/.ninja_log', 'built again'),
    );
    expect(cleaned).toMatchObject({ code: 0 });
    expect(cleaned.said).toContain('kept build/dev: it was used');
    expect(cleaned.said).toContain('build/.removing-asan-7: an earlier clean did not finish');
    expect(existsSync(join(root, 'build/dev/.ninja_log'))).toBe(true);
    expect(readdirSync(join(root, 'tmp/check'))).toEqual(logs.slice(1));
  });

  it('clean waits for a first configure, which has no cache yet, and says that all of it goes', async () => {
    write('build/dev/plan.md', 'x');
    write('build/notes/plan.md', 'the only copy');
    const cleaned = await whileHeld('dev', ['bin/dev', 'clean'], () => configured('dev'));
    expect(cleaned).toMatchObject({ code: 0 });
    expect(cleaned.said).toContain('removed build/dev (everything in it)');
    expect(existsSync(join(root, 'build/dev'))).toBe(false);

    const rest = await command(['bin/dev', 'clean', '--all']);
    expect(rest).toMatchObject({ code: 0 });
    expect(rest.stderr).toContain("left in build/, not CMake's: notes");
    expect(readdirSync(join(root, 'build'))).toEqual(['notes']);
    expect(readFileSync(join(root, 'build/notes/plan.md'), 'utf8')).toBe('the only copy');
    expect((await command(['bin/dev', 'clean', '--help'])).stdout).toContain(
      'EVERYTHING inside a build tree goes, your own notes and files too',
    );
  });

  it('a program started by run keeps the tree when the wrapper is killed, and no argument is printed', async () => {
    write('build/dev/build.ninja', '');
    const done = join(root, 'done');
    write(
      'build/dev/tool',
      `#!/bin/sh\n: > "${root}/reading"; while [ ! -e "${done}" ]; do sleep 0.05; done\n`,
    );
    chmodSync(join(root, 'build/dev/tool'), 0o755);
    const wrapper = Bun.spawn(['bin/dev', 'run', 'tool', 'secret-token'], {
      cwd: root,
      env: { ...process.env, [HELD_ENV]: '', PATH: `${root}/stubs:${process.env.PATH}` },
      stdout: 'pipe',
    });
    while (!existsSync(join(root, 'reading'))) await Bun.sleep(20);
    wrapper.kill('SIGKILL');
    await wrapper.exited;
    const built = command(['bin/dev', 'build']);
    try {
      expect(await Promise.race([built, Bun.sleep(1500)])).toBeUndefined();
    } finally {
      writeFileSync(done, ''); // Nobody else ends the program: its wrapper is gone.
      await built;
    }
    expect(await built).toMatchObject({ code: 0 });

    stub('valgrind', ':');
    const profiled = await command(['bin/dev', 'profile', 'status', 'secret-token']);
    expect(`${profiled.stdout}${profiled.stderr}`).not.toContain('secret-token');
  });

  it('builds one at a time over all worktrees, and gives its turn back before a program runs', async () => {
    const inherited = process.env[HELD_ENV];
    const turn = await takeTurn('bin/dev test', undefined, root);
    process.env[HELD_ENV] = inherited ?? '';
    const waits = async (argv: string[], builds: boolean) => {
      const started = command(argv);
      const ended = await Promise.race([started, Bun.sleep(1500)]);
      expect({ argv, waits: ended === undefined }).toEqual({ argv, waits: builds });
      return started;
    };
    // Neither compiles.
    await waits(['bin/dev', 'deps'], false);
    await waits(['bin/check', '--files', 'README.md', '--from', 'ts-lint'], false);
    const waiting = [
      ['bin/dev', 'test', 'Store'],
      ['bin/check', '--fast', '--from', 'standalone'],
    ].map((argv) => waits(argv, true));
    await Bun.sleep(1600);
    turn[Symbol.dispose]();
    const [test] = await Promise.all(waiting);
    expect(test?.stderr).toContain(`it is the turn of pid ${process.pid} (bin/dev test in `);
    expect(test?.stderr).toContain("bin/dev remote 'bin/dev test Store'");
    expect(test?.code).toBe(0);

    write('build/dev/build.ninja', '');
    write('build/dev/tool', `#!/bin/sh\ncat "${root}/tmp/locks/turn"; exec bin/dev build asan\n`);
    chmodSync(join(root, 'build/dev/tool'), 0o755);
    expect(await command(['bin/dev', 'run', 'tool'])).toMatchObject({ code: 0 });
  });

  it('finds the suites of a compile database that names no output', async () => {
    const database = [
      {
        directory: `${root}/build/dev`,
        file: `${root}/tests/a_test.cpp`,
        command: 'c++ -o tests/CMakeFiles/a_test.dir/a_test.cpp.o -c a_test.cpp',
      },
    ];
    write('database.json', JSON.stringify(database));
    expect(suitesOf(join(root, 'database.json')).map(({ target }) => target)).toEqual(['a_test']);
  });

  it('bin/check --from goes on after a fixed step, and never calls that a gate', async () => {
    const rest = await command(['bin/check', '--fast', '--from', 'standalone']);
    expect(rest).toMatchObject({ code: 0 });
    expect(rest.calls).toHaveLength(2);
    expect(rest.stdout).toContain("from 'standalone' on: 11 earlier step(s) NOT run");
    expect(rest.stdout).toContain('NOT a gate: run bin/check before you push');
    expect(rest.stdout).not.toContain('gate green');

    stub('cmake', 'exit 4');
    const failed = await command(['bin/check', '--fast', '--from', 'standalone']);
    expect(failed.code).toBe(4);
    expect(failed.stderr).toContain('go on from it: bin/check --fast --from standalone\n');

    // `--fast` leaves the sanitizer build out; a typo is no step at all.
    expect((await command(['bin/check', '--fast', '--from', 'asan-test'])).stderr).toContain(
      "this run has no step 'asan-test'",
    );
    const typo = await command(['bin/check', '--from', 'asan']);
    expect(typo).toMatchObject({ code: 2, calls: [] });
    expect(typo.stderr).toContain("no step 'asan': dependencies, format");
  });

  it('bin/check --changed stops when nothing differs from origin/main', async () => {
    write('.gitignore', 'tmp/\ncalls\nstubs/\n');
    const git = async (...argv: string[]) =>
      expect(
        (await run(['git', '-c', 'user.name=t', '-c', 'user.email=t@example.com', ...argv], root))
          .code,
      ).toBe(0);
    await git('init', '-q');
    await git('add', '-A');
    await git('commit', '-qm', 'all');
    await git('update-ref', 'refs/remotes/origin/main', 'HEAD');
    const clean = await command(['bin/check', '--changed']);
    expect(clean).toMatchObject({ code: 0, calls: [] });
    expect(clean.stdout).toContain('nothing to check');
  });

  it('bin/check fetches the missing grammars first, and names the command when it cannot', async () => {
    stub('cmake', 'echo "no network"; exit 1');
    const offline = await command(['bin/check', '--files', 'README.md'], {
      CPM_SOURCE_CACHE: join(root, 'empty-cache'),
    });
    expect(offline.code).not.toBe(0);
    expect(offline.stdout).toMatch(/fetch \d+ pinned grammar\(s\) missing from the CPM cache/);
    expect(offline.stderr).toContain('Re-run just this step: bin/dev deps');
    expect(offline.calls).toHaveLength(1); // The deps configure, and nothing after it.
    // `deps` is no gate step: `--from deps` would be refused.
    expect(offline.stderr).toContain('go on from it: bin/check --files README.md\n');
  });

  it('prints a command that is safe to paste, whatever the file is called', async () => {
    const name = "engine/a b;$(x)'.cpp";
    write(name, 'int   x;\n');
    const failed = await command(['bin/check', '--files', name], { CLANG_FORMAT: 'absent' });
    expect(failed.code).not.toBe(0);
    const hint = /go on from it: (.*)\n/.exec(failed.stderr)?.[1] ?? '';
    const read = await run(['sh', '-c', `printf '%s\\n' ${hint}`]);
    expect(read.stdout.split('\n').slice(0, 3)).toEqual(['bin/check', '--files', name]);

    // Typed below the root, it goes there first, and names the file from there.
    const below = await command(['sh', '-c', 'cd engine && ../bin/check --files *.cpp'], {
      CLANG_FORMAT: 'absent',
    });
    expect(below.stderr).toContain(`go on from it: cd ${root} && ${hint}\n`);
  });
});
