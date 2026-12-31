import { describe, expect, it } from 'bun:test';
import { chmodSync, rmSync } from 'node:fs';
import { join } from 'node:path';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { canConfigureWindows, configureWindows } from '../lib/windows-tree.ts';
import {
  configureDev,
  expectCounts,
  graphLiteEnvironment,
  hostProblem,
  MACOS_DEV_OPTIONS,
  macosDevEnvironment,
  NATIVE_TARGETS,
  parseArgs,
  parseSetOutput,
  prependPath,
  profiledSystems,
  VS_COMPONENTS,
  WINDOWS_DEV_OPTIONS,
  windowsDevEnvironment,
} from './native-build.ts';
import { TARGETS } from './package.ts';

describe('native release build', () => {
  it('builds exactly the packager targets that are not Linux', () => {
    expect([...NATIVE_TARGETS].sort()).toEqual(
      TARGETS.filter((t) => !t.startsWith('linux-')).sort(),
    );
  });

  it('takes one mode and refuses anything else by name', () => {
    const target = { kind: 'target', target: 'darwin-arm64' };
    expect(parseArgs(['--target', 'darwin-arm64'])).toEqual({ ...target, profile: 'use' });
    expect(parseArgs(['--target', 'darwin-arm64', '--profile', 'generate'])).toEqual({
      ...target,
      profile: 'generate',
    });
    expect(() => parseArgs(['--target', 'darwin-arm64', '--profile', 'off'])).toThrow(/usage/);
    expect(parseArgs(['--graph-lite'])).toEqual({ kind: 'graph-lite' });
    // The whole suite, built and run: release.yml. A cell of ci.yml names its part.
    const whole = { suite: 'whole', shard: '1/1' };
    const both = [
      { phase: 'build', ...whole },
      { phase: 'test', ...whole },
    ];
    expect(parseArgs(['--windows-dev'])).toEqual({ kind: 'windows-dev', parts: both });
    expect(parseArgs(['--macos-dev'])).toEqual({ kind: 'macos-dev', parts: both });
    expect(parseArgs(['--macos-dev', 'test', 'platform', '2/2'])).toEqual({
      kind: 'macos-dev',
      parts: [{ phase: 'test', suite: 'platform', shard: '2/2' }],
    });
    for (const part of [
      ['build'],
      ['build', 'none', '1/1'],
      ['run', 'whole', '1/1'],
      ['build', 'whole', ''],
    ])
      expect(() => parseArgs(['--windows-dev', ...part])).toThrow(/usage/);
    expect(() => parseArgs(['--target', 'linux-x64'])).toThrow(/'linux-x64': expected one of/);
    expect(() => parseArgs([])).toThrow(/got: nothing/);
    expect(() => parseArgs(['--target'])).toThrow(/usage/);
    expect(() => parseArgs(['--graph-lite', '--target', 'darwin-x64'])).toThrow(/usage/);
  });

  it('says at once when a compiler makes no program that counts, and where to leave it out', async () => {
    using scratch = scratchDir('ulsp-no-counts-');
    const compiler = join(scratch.dir, 'clang++');
    await Bun.write(
      compiler,
      '#!/bin/sh\necho fake clang 1\necho "cannot find clang_rt.profile" >&2\nexit 1\n',
    );
    chmodSync(compiler, 0o755);
    const asked = expectCounts({ ...process.env, CXX: compiler });
    await expect(asked).rejects.toThrow(
      /^CXX \(fake clang 1\) makes no program that counts.*\n.*clang_rt\.profile\nFix: take this system out of ULSP_PROFILED/,
    );
    expect(await profiledSystems()).toContain('linux');
  });

  it('builds a target only where its runner is: both macOS ones on arm64', () => {
    expect(hostProblem('darwin-arm64', 'darwin', 'arm64')).toBeUndefined();
    expect(hostProblem('darwin-x64', 'darwin', 'arm64')).toBeUndefined();
    expect(hostProblem('windows-x64', 'win32', 'x64')).toBeUndefined();
    expect(hostProblem('darwin-x64', 'darwin', 'x64')).toBe(
      'darwin-x64 is built on darwin/arm64; this host is darwin/x64',
    );
    expect(hostProblem('windows-x64', 'linux', 'x64')).toContain('this host is linux/x64');
  });

  it("reads vcvars64's environment from `set`, without cmd's drive pseudo-variables", () => {
    const out =
      '=C:=C:\\work\r\nPath=C:\\VS\\bin;C:\\Windows\r\nINCLUDE=C:\\VS\\include\r\nEMPTY=\r\n';
    expect(parseSetOutput(out)).toEqual({
      Path: 'C:\\VS\\bin;C:\\Windows',
      INCLUDE: 'C:\\VS\\include',
      EMPTY: '',
    });
  });

  it("puts Visual Studio's LLVM first on the path, under the key Windows already uses", () => {
    // Two keys differing only in case would leave which PATH wins to the spawner.
    expect(prependPath({ Path: 'C:\\Windows', X: '1' }, 'C:\\VS\\Llvm\\x64\\bin')).toEqual({
      Path: 'C:\\VS\\Llvm\\x64\\bin;C:\\Windows',
      X: '1',
    });
    expect(prependPath({}, 'C:\\llvm')).toEqual({ PATH: 'C:\\llvm' });
  });

  it('makes the shared graph-lite DLL visible to Windows test discovery and execution', () => {
    const env = windowsDevEnvironment({ Path: 'C:\\Windows', INCLUDE: 'sdk' }, 4);
    expect(env).toEqual({
      Path: `${join(REPO_ROOT, 'build', 'dev', 'graph-lite')};C:\\Windows`,
      INCLUDE: 'sdk',
      CTEST_PARALLEL_LEVEL: '4',
    });
  });

  it("keeps the suites' files on the disk of the checkout, not on the runner's slow C:", () => {
    const temp = 'D:\\a\\_temp';
    const env = { TEMP: 'C:\\Users\\RUNNER~1\\Temp', TMP: 'C:\\Temp', RUNNER_TEMP: temp };
    expect(windowsDevEnvironment(env, 4)).toMatchObject({ TEMP: temp, TMP: temp });
    // Off Actions there is nothing to prefer.
    expect(windowsDevEnvironment({ TEMP: 'C:\\Temp' }, 4)).toMatchObject({ TEMP: 'C:\\Temp' });
  });

  it('builds no Windows tree without its persistence suite, configured now or before', async () => {
    using scratch = scratchDir('ulsp-windows-dev-');
    const { dir } = scratch;
    const tests = join(dir, 'tests/graph-lite/CTestTestfile.cmake');
    let configured = 0;
    const configure = async () => {
      configured++;
      await Bun.write(join(dir, 'build.ninja'), '');
      await Bun.write(tests, 'subdirs("other")\n');
    };
    // The second time the tree is there, and what it lacks it still lacks.
    for (const _ of ['first', 'again'])
      await expect(configureDev('windows-dev', dir, configure)).rejects.toThrow(
        'registers no graph_lite_persistence_windows_test',
      );
    await configureDev('macos-dev', dir, configure);
    await Bun.write(tests, 'include("graph_lite_persistence_windows_test[1]_include.cmake")\n');
    await configureDev('windows-dev', dir, configure);
    expect(configured).toBe(1);
  });

  it.skipIf(!canConfigureWindows())(
    'compiles the Windows cells without debug info',
    async () => {
      using scratch = scratchDir('ulsp-windows-dev-');
      await Bun.write(join(scratch.dir, 'a.cpp'), 'int a;\n');
      await Bun.write(
        join(scratch.dir, 'CMakeLists.txt'),
        'cmake_minimum_required(VERSION 3.24)\nproject(p LANGUAGES C CXX)\nadd_library(a a.cpp)\n',
      );
      const flags = async (options: readonly string[]) => {
        const tree = await configureWindows(scratch.dir, options);
        const ninja = await Bun.file(join(tree, 'build.ninja')).text();
        return /^ {2}FLAGS = (.*)$/m.exec(ninja)?.[1];
      };
      const without = await flags(WINDOWS_DEV_OPTIONS);
      // Still a Debug build, on the debug runtime.
      expect(without).toStartWith('-O0 -std=gnu++20 -D_DEBUG');
      expect(without).not.toMatch(/ -g/);
      rmSync(join(scratch.dir, 'build'), { recursive: true });
      expect(await flags([])).toStartWith('-O0 -g -Xclang -gcodeview ');
    },
    60_000,
  );

  it('makes no debug info on macOS either, as every lane of CI that no sanitizer reports from', () => {
    // It was 1,085 MB of the 10 GB that all of main's caches share, where 330 hold the objects.
    expect(MACOS_DEV_OPTIONS).toEqual(['-DULSP_DEBUG_INFO=OFF']);
  });

  it('compiles graph-lite alone through ccache where there is one', () => {
    const env = { PATH: '/bin' };
    expect(graphLiteEnvironment(env, 'win32', false)).toEqual(env);
    expect(graphLiteEnvironment(env, 'win32', true)).toEqual({
      ...env,
      CMAKE_CXX_COMPILER_LAUNCHER: 'ccache',
    });
    // A new Xcode behind the same /usr/bin/c++ is another compiler here too.
    expect(graphLiteEnvironment(env, 'darwin', true)).toMatchObject({
      CCACHE_COMPILERCHECK: '%compiler% --version',
    });
  });

  it('requires the Visual Studio clang, so its STL never meets an older standalone LLVM', () => {
    expect(VS_COMPONENTS).toContain('Microsoft.VisualStudio.Component.VC.Llvm.Clang');
  });
});

const tools = Bun.which('ccache') !== null && Bun.which('g++') !== null;
describe.skipIf(!tools)('the macOS compiler cache', () => {
  it('misses once the compiler it runs is another behind the same file, whatever `c++` is', async () => {
    // /usr/bin/c++ is such a file, and so is the launcher of a Clang that Homebrew upgraded.
    using scratch = scratchDir('ulsp-native-build-');
    const { dir } = scratch;
    const compiler = join(dir, 'cxx');
    await Bun.write(
      compiler,
      `#!/bin/sh\n[ "$1" = --version ] && exec cat "${dir}/version"\nexec g++ "$@"\n`,
    );
    chmodSync(compiler, 0o755);
    await Bun.write(join(dir, 'a.cpp'), 'int f() { return 1; }\n');
    const env = {
      ...macosDevEnvironment(process.env, 1),
      CCACHE_DIR: join(dir, 'cache'),
      CCACHE_CONFIGPATH: join(dir, 'none'),
    };
    const misses: string[] = [];
    for (const version of ['1.0', '1.0', '2.0']) {
      await Bun.write(join(dir, 'version'), version);
      await run(['ccache', '--zero-stats'], dir, env);
      const built = await run(['ccache', compiler, '-c', 'a.cpp', '-o', 'a.o'], dir, env);
      expect(built.code).toBe(0);
      const stats = (await run(['ccache', '--print-stats'], dir, env)).stdout;
      misses.push(/^cache_miss\t(\d+)$/m.exec(stats)?.[1] ?? 'unread');
    }
    expect(misses).toEqual(['1', '0', '1']);
  });
});
