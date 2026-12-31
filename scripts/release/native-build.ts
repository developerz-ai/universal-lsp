#!/usr/bin/env bun
/**
 * The macOS and Windows builds, defined once. release.yml's `native` job runs `--target` to
 * ship, and its `macos` job the engine's suite before anything is signed; ci.yml's
 * `portability` job runs the rest on a pull request or on main.
 *
 *   bun run scripts/release/native-build.ts --target darwin-arm64|darwin-x64|windows-x64 [--profile generate]
 *   bun run scripts/release/native-build.ts --graph-lite
 *   bun run scripts/release/native-build.ts --windows-dev|--macos-dev [part|own|build|test <suite> <shard>]
 *
 * `--target` configures and builds the `release-static` preset, stages the
 * binary and its symbols (macOS: a .dSYM, then strip and ad-hoc re-sign), and
 * smokes it: `ulsp --version`, then every plugin sample (scripts/grammar-smoke.ts).
 * Under Actions it exports BINARY and DEBUG through $GITHUB_ENV for packaging. The build takes the
 * profile of its system and is asked whether that still fits (profile-fit.ts); `--profile generate`
 * leaves the binary that makes a new one in the build tree, for profile.ts, and ships nothing.
 *
 * `--graph-lite` builds graph-lite standalone with the same toolchain: the PR
 * lane's cheap portability check (ci.yml `portability`).
 *
 * `--windows-dev` and `--macos-dev` build the `dev` preset with that toolchain and run the
 * whole suite: the engine's tests off Linux (release.yml `macos`). ci.yml's `portability` takes
 * the two halves apart and names what of it one cell does: `build platform 1/2`, then
 * `test platform 1/2` (scripts/suite-shard.ts; `whole` is every suite), and `part` and `own` before
 * them when the cells share out what they compile.
 *
 * WINDOWS TOOLCHAIN: the clang that ships inside the Visual Studio install the
 * build links against, never a separately installed LLVM. The MSVC STL refuses a
 * clang older than the one it was released with (STL1000), so a runner image
 * that upgrades Visual Studio ahead of its standalone LLVM breaks every build;
 * the bundled clang moves with its own STL by construction. vcvars64 supplies the
 * SDK and runtime library paths; the bundled LLVM bin goes first on PATH so the
 * linker (lld), archiver and resource compiler are that same release.
 */
import { existsSync, mkdirSync } from 'node:fs';
import { appendFile, cp } from 'node:fs/promises';
import { availableParallelism } from 'node:os';
import { join } from 'node:path';

import { OWN_GROUP, run, track } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok, step } from '../lib/log.ts';
import { scratchDir } from '../lib/scratch.ts';
import { expectWholeThrows, LINKED_OBJECTS } from '../lib/windows-throws.ts';

export const NATIVE_TARGETS = ['darwin-arm64', 'darwin-x64', 'windows-x64'] as const;
export type NativeTarget = (typeof NATIVE_TARGETS)[number];

/**
 * The host each target is built on. Apple's clang compiles for both of its CPUs, and Rosetta runs
 * what it made for the other: an Intel runner takes 30 minutes where an arm64 one takes 11. The
 * install job runs the files on an Intel Mac.
 */
const HOST: Record<NativeTarget, { platform: NodeJS.Platform; arch: string }> = {
  'darwin-arm64': { platform: 'darwin', arch: 'arm64' },
  'darwin-x64': { platform: 'darwin', arch: 'arm64' },
  'windows-x64': { platform: 'win32', arch: 'x64' },
};

/** The CPU of a macOS binary, as `lipo` and CMake name it. Said, so it is never the host's. */
export const DARWIN_CPU: Partial<Record<NativeTarget, string>> = {
  'darwin-arm64': 'arm64',
  'darwin-x64': 'x86_64',
};

/** Visual Studio components the Windows build needs: the MSVC toolset and its bundled clang. */
export const VS_COMPONENTS = [
  'Microsoft.VisualStudio.Component.VC.Tools.x86.x64',
  'Microsoft.VisualStudio.Component.VC.Llvm.Clang',
];

/** The commands of scripts/suite-shard.ts a cell runs, in their order. */
const PHASES = ['part', 'own', 'build', 'test'] as const;
const isPhase = (word = ''): word is Part['phase'] => PHASES.some((phase) => phase === word);

/** What of the engine's suite one cell builds or runs. */
export interface Part {
  phase: (typeof PHASES)[number];
  suite: 'platform' | 'whole';
  shard: string;
}

export type Mode =
  | { kind: 'target'; target: NativeTarget; profile: 'use' | 'generate' }
  | { kind: 'graph-lite' }
  | { kind: 'windows-dev' | 'macos-dev'; parts: Part[] };

const WHOLE: Part[] = [
  { phase: 'build', suite: 'whole', shard: '1/1' },
  { phase: 'test', suite: 'whole', shard: '1/1' },
];

export function parseArgs(argv: string[]): Mode {
  if (argv.length === 1 && argv[0] === '--graph-lite') return { kind: 'graph-lite' };
  if (argv[0] === '--windows-dev' || argv[0] === '--macos-dev') {
    const kind = argv[0] === '--windows-dev' ? 'windows-dev' : 'macos-dev';
    if (argv.length === 1) return { kind, parts: WHOLE };
    const [, phase, suite, shard = ''] = argv;
    if (
      argv.length === 4 &&
      isPhase(phase) &&
      (suite === 'platform' || suite === 'whole') &&
      /^\d+\/\d+$/.test(shard)
    )
      return { kind, parts: [{ phase, suite, shard }] };
  }
  const [, name, ...rest] = argv;
  if (argv[0] === '--target' && name && ['', '--profile generate'].includes(rest.join(' '))) {
    const target = name as NativeTarget;
    const profile = rest.length === 0 ? 'use' : 'generate';
    if (NATIVE_TARGETS.includes(target)) return { kind: 'target', target, profile };
    throw new Error(`--target '${name}': expected one of ${NATIVE_TARGETS.join(', ')}`);
  }
  throw new Error(
    `usage: native-build.ts --target <${NATIVE_TARGETS.join('|')}> [--profile generate] | --graph-lite | --windows-dev|--macos-dev [${PHASES.join('|')} platform|whole <index>/<total>] (got: ${argv.join(' ') || 'nothing'})`,
  );
}

/** Why `target` cannot be built here, or undefined when this host builds it. */
export function hostProblem(
  target: NativeTarget,
  platform: NodeJS.Platform,
  arch: string,
): string | undefined {
  const want = HOST[target];
  if (want.platform === platform && want.arch === arch) return undefined;
  return `${target} is built on ${want.platform}/${want.arch}; this host is ${platform}/${arch}`;
}

/**
 * The environment `set` prints after vcvars64, as a map. cmd also lists its
 * per-drive working directories as `=C:=C:\…`; those are not variables and are
 * dropped.
 */
export function parseSetOutput(text: string): Record<string, string> {
  const env: Record<string, string> = {};
  for (const line of text.split(/\r?\n/)) {
    const m = /^([^=]+)=(.*)$/.exec(line);
    if (m) env[m[1] as string] = m[2] as string;
  }
  return env;
}

/** `dir` first on the search path. Windows names it `Path`; the key is matched case-insensitively. */
export function prependPath(env: Record<string, string>, dir: string): Record<string, string> {
  const key = Object.keys(env).find((k) => k.toUpperCase() === 'PATH') ?? 'PATH';
  const rest = env[key];
  return { ...env, [key]: rest ? `${dir};${rest}` : dir };
}

async function capture(argv: string[], env?: Record<string, string | undefined>) {
  const res = await run(argv, REPO_ROOT, env);
  if (res.code !== 0) {
    throw new Error(`\`${argv.join(' ')}\` exited ${res.code}:\n${res.stderr}${res.stdout}`);
  }
  return res.stdout;
}

/** Streams output: a build log is read in the job, not after it. */
async function stream(argv: string[], env: Record<string, string | undefined>): Promise<void> {
  step(argv.join(' '));
  const proc = Bun.spawn(argv, {
    cwd: REPO_ROOT,
    env,
    stdout: 'inherit',
    stderr: 'inherit',
    detached: OWN_GROUP,
  });
  const code = await track(proc, proc.exited);
  if (code !== 0) throw new Error(`\`${argv.join(' ')}\` exited ${code}`);
}

/** vcvars64's environment with Visual Studio's own clang as CC/CXX. */
async function windowsToolchain(): Promise<Record<string, string>> {
  const vswhere = join(
    process.env['ProgramFiles(x86)'] ?? 'C:\\Program Files (x86)',
    'Microsoft Visual Studio\\Installer\\vswhere.exe',
  );
  if (!existsSync(vswhere)) throw new Error(`${vswhere} not found: no Visual Studio installer`);
  const requires = VS_COMPONENTS.flatMap((c) => ['-requires', c]);
  const root = (
    await capture([
      vswhere,
      '-latest',
      '-products',
      '*',
      ...requires,
      '-property',
      'installationPath',
    ])
  ).trim();
  if (!root) {
    throw new Error(
      `vswhere found no Visual Studio with ${VS_COMPONENTS.join(' + ')}. ` +
        'Install "C++ Clang tools for Windows" in the Visual Studio Installer.',
    );
  }

  // A batch file, not `cmd /c "…"`: cmd's quote stripping mangles a quoted path
  // followed by more arguments.
  using scratch = scratchDir('ulsp-vcvars-');
  const bat = join(scratch.dir, 'env.bat');
  const vcvars = join(root, 'VC\\Auxiliary\\Build\\vcvars64.bat');
  await Bun.write(bat, `@call "${vcvars}" >nul || exit /b 1\r\n@set\r\n`);
  const env = parseSetOutput(await capture(['cmd.exe', '/d', '/c', bat]));
  const llvm = join(root, 'VC\\Tools\\Llvm\\x64\\bin');
  const clang = join(llvm, 'clang.exe');
  if (!existsSync(clang)) throw new Error(`${clang} not found under ${root}`);
  const version = (await capture([clang, '--version'])).split(/\r?\n/)[0];
  ok(`Visual Studio ${root}; ${version}`);
  return { ...prependPath(env, llvm), CC: clang, CXX: join(llvm, 'clang++.exe') };
}

export async function toolchain(): Promise<Record<string, string | undefined>> {
  if (process.platform === 'win32') return windowsToolchain();
  if ((await run(['sh', '-c', 'command -v ninja'])).code !== 0) {
    throw new Error('ninja not on PATH — install it first (macOS: brew install ninja)');
  }
  return { ...process.env };
}

interface Staged {
  binary: string;
  debug: string;
}

async function stage(target: NativeTarget, env: Record<string, string | undefined>) {
  const built = 'build/release-static';
  if (target === 'windows-x64') {
    return { binary: `${built}/ulsp.exe`, debug: `${built}/ulsp.pdb` } satisfies Staged;
  }
  // Symbols into a .dSYM bundle, then strip. Stripping invalidates the linker's
  // ad-hoc signature, and arm64 macOS refuses to run an unsigned binary.
  mkdirSync(join(REPO_ROOT, 'out'), { recursive: true });
  await cp(join(REPO_ROOT, built, 'ulsp'), join(REPO_ROOT, 'out/ulsp'));
  // dsymutil only warns when it finds no debug map (an LTO link that kept no
  // objects): the symbols artifact would ship empty, so that is a failure here.
  const dsym = await run(['dsymutil', `${built}/ulsp`, '-o', 'out/ulsp.dSYM'], REPO_ROOT, env);
  process.stderr.write(dsym.stderr);
  if (dsym.code !== 0 || /no debug symbols/.test(dsym.stderr + dsym.stdout)) {
    throw new Error(`dsymutil found no debug symbols in ${built}/ulsp (exit ${dsym.code})`);
  }
  // -x: local symbols only. A bare strip made the binary abort (SIGABRT) on
  // `--version`: it also drops the exported weak operator new/delete that dyld
  // coalesces across the process, splitting the heap between libc++ (system
  // malloc) and this binary (mimalloc).
  await stream(['strip', '-x', 'out/ulsp'], env);
  await stream(['codesign', '--force', '--sign', '-', 'out/ulsp'], env);
  return { binary: 'out/ulsp', debug: 'out/ulsp.dSYM' } satisfies Staged;
}

/** The systems whose binary has a profile, as cmake/ReleaseStatic.cmake has them. */
export async function profiledSystems(): Promise<string[]> {
  const text = await Bun.file(join(REPO_ROOT, 'cmake/ReleaseStatic.cmake')).text();
  const systems = /^set\(ULSP_PROFILED_SYSTEMS ([a-z ]+)\)$/m.exec(text)?.[1];
  if (systems === undefined)
    throw new Error('cmake/ReleaseStatic.cmake has no line set(ULSP_PROFILED_SYSTEMS ..)');
  return systems.split(' ');
}

/** What merges the counts of a program that the compiler of `env` made: its own, no older one reads them. */
export async function profdataOf(env: Record<string, string | undefined>): Promise<string> {
  const asked = [env.CXX ?? 'clang++', '-print-prog-name=llvm-profdata'];
  const { code, stdout, stderr } = await run(asked, undefined, env);
  if (code !== 0)
    throw new Error(`\`$CXX -print-prog-name=llvm-profdata\` exited ${code}: ${stderr.trim()}`);
  return stdout.trim();
}

/**
 * Whether this compiler can make a program that counts, asked of one that does nothing: the build
 * would say it at its last step, a quarter of an hour from now.
 */
export async function expectCounts(env: Record<string, string | undefined>): Promise<void> {
  using scratch = scratchDir('ulsp-counts-');
  const source = join(scratch.dir, 'counts.cpp');
  await Bun.write(source, 'int main() { return 0; }\n');
  const compiler = env.CXX ?? 'clang++';
  const made = [compiler, '-fprofile-generate', source, '-o', join(scratch.dir, 'counts.exe')];
  const done = await run(made, scratch.dir, env);
  const merge =
    done.code === 0 && (await run([await profdataOf(env), '--version'], scratch.dir, env));
  if (merge !== false && merge.code === 0) return;
  const version = (await run([compiler, '--version'], scratch.dir, env)).stdout.split('\n')[0];
  throw new Error(
    `CXX (${version || 'it tells no version'}) makes no program that counts: its profile runtime or its llvm-profdata is missing.\n` +
      `${done.stderr}${merge === false ? '' : merge.stderr}` +
      'Fix: take this system out of ULSP_PROFILED_SYSTEMS in cmake/ReleaseStatic.cmake',
  );
}

async function buildTarget(target: NativeTarget, profile: 'use' | 'generate'): Promise<void> {
  const problem = hostProblem(target, process.platform, process.arch);
  if (problem) throw new Error(problem);
  const env = await toolchain();
  if (profile === 'generate') await expectCounts(env);
  // The commit a crash file names; Actions sets GITHUB_SHA.
  const commit = `-DULSP_COMMIT=${process.env.GITHUB_SHA ?? 'unknown'}`;
  const cpu = DARWIN_CPU[target];
  const options = [commit, `-DULSP_PROFILE=${profile}`];
  if (cpu) options.push(`-DCMAKE_OSX_ARCHITECTURES=${cpu}`);
  await stream(['cmake', '--preset', 'release-static', ...options], env);
  // -k 0: one run names every file that does not compile. A second one costs half an hour.
  await stream(['cmake', '--build', '--preset', 'release-static', '--', '-k', '0'], env);
  if (profile === 'generate') return ok(`${target}: built to count, in build/release-static`);
  if ((await profiledSystems()).includes(target.split('-')[0] as string))
    await stream(
      ['bun', 'run', 'scripts/release/profile-fit.ts', join(REPO_ROOT, 'build/release-static')],
      env,
    );
  if (target === 'windows-x64') {
    // cmake/ReleaseStatic.cmake has the linker leave them; none there is an error too.
    const objects = await expectWholeThrows(
      join(REPO_ROOT, 'build/release-static/lto'),
      LINKED_OBJECTS,
    );
    ok(`every exception ${objects} objects throw can be copied`);
  }
  const staged = await stage(target, env);
  // Rosetta runs either, so nothing below would tell the wrong one under the right name.
  const built = cpu && (await capture(['lipo', '-archs', join(REPO_ROOT, staged.binary)])).trim();
  if (built !== cpu) throw new Error(`${staged.binary} is for ${built}; ${target} is ${cpu}`);

  // Byte-exact, as the release checks it: a Windows text-mode "\r\n" fails here.
  await stream(['bun', 'run', 'scripts/release/version-check.ts', '--binary', staged.binary], env);
  await stream(['bun', 'run', 'scripts/grammar-smoke.ts', staged.binary], env);

  const exported = process.env.GITHUB_ENV;
  if (exported) await appendFile(exported, `BINARY=${staged.binary}\nDEBUG=${staged.debug}\n`);
  ok(`${target}: ${staged.binary} built and smoked`);
}

async function buildGraphLite(): Promise<void> {
  const env = graphLiteEnvironment(
    await toolchain(),
    process.platform,
    Bun.which('ccache') !== null,
  );
  const dir = 'build/graph-lite-standalone';
  await stream(
    ['cmake', '-S', 'graph-lite', '-B', dir, '-G', 'Ninja', '-DCMAKE_BUILD_TYPE=Release'],
    env,
  );
  await stream(['cmake', '--build', dir], env);
  ok(`graph-lite standalone builds on ${process.platform}/${process.arch}`);
}

/**
 * No debug info in the Windows cells: nobody opens a debugger there, and with it lld writes a PDB
 * beside each of 85 test binaries. CMake's own switch, which it keeps from a project that asks
 * for no more than 3.24 (policy CMP0141).
 */
export const WINDOWS_DEV_OPTIONS = [
  '-DCMAKE_POLICY_DEFAULT_CMP0141=NEW',
  '-DCMAKE_MSVC_DEBUG_INFORMATION_FORMAT=',
];

/** Nor in the macOS ones: it was two thirds of their compiler cache. */
export const MACOS_DEV_OPTIONS = ['-DULSP_DEBUG_INFO=OFF'];

export function windowsDevEnvironment(
  env: Record<string, string>,
  workers: number,
): Record<string, string> {
  // A runner's own temporary directory is on C:, its slow disk; RUNNER_TEMP is beside the
  // checkout. The suites make their source trees and caches there.
  const temp = env.RUNNER_TEMP;
  // CMake places the graph-lite DLL in its target's subdirectory. Both
  // GoogleTest discovery during the build and CTest need it on the DLL path.
  return {
    ...prependPath(env, join(REPO_ROOT, 'build', 'dev', 'graph-lite')),
    ...(temp ? { TEMP: temp, TMP: temp } : {}),
    CTEST_PARALLEL_LEVEL: String(workers),
  };
}

/**
 * ccache knows a compiler by its file's size and time. /usr/bin/c++ is a stub that stays as it is
 * when the Xcode behind it changes, so ccache asks the compiler it is about to run which one it
 * is: ~20 ms a compile, and true of any other compiler CC and CXX name.
 */
const MACOS_CCACHE = { CCACHE_COMPILERCHECK: '%compiler% --version' };
export const macosDevEnvironment = (env: Record<string, string | undefined>, workers: number) => ({
  ...env,
  ...MACOS_CCACHE,
  CTEST_PARALLEL_LEVEL: String(workers),
});

/** graph-lite on its own has no ccache in its CMake files, which are an embedder's: from here. */
export const graphLiteEnvironment = (
  env: Record<string, string | undefined>,
  platform: NodeJS.Platform,
  ccache: boolean,
) => ({
  ...env,
  ...(platform === 'darwin' ? MACOS_CCACHE : {}),
  ...(ccache ? { CMAKE_CXX_COMPILER_LAUNCHER: 'ccache' } : {}),
});

/** The environment of the `dev` preset's build and suite on this machine. */
async function devEnvironment(kind: 'windows-dev' | 'macos-dev') {
  const workers = availableParallelism();
  if (kind === 'windows-dev') {
    const problem = hostProblem('windows-x64', process.platform, process.arch);
    if (problem) throw new Error(problem);
    return windowsDevEnvironment(await windowsToolchain(), workers);
  }
  if (process.platform !== 'darwin') {
    throw new Error(`--macos-dev runs on macOS; this host is ${process.platform}`);
  }
  return macosDevEnvironment(await toolchain(), workers);
}

/** The suites that must be there on Windows whatever the shard: a plan without them tests nothing. */
const WINDOWS_ONLY = 'graph_lite_persistence_windows_test';

/** Configures `tree` unless it is; whoever did it, on Windows it must have that suite. */
export async function configureDev(
  kind: 'windows-dev' | 'macos-dev',
  tree: string,
  configure: () => Promise<void>,
): Promise<void> {
  if (!existsSync(join(tree, 'build.ninja'))) await configure();
  if (kind !== 'windows-dev') return;
  const registered = await Bun.file(join(tree, 'tests/graph-lite/CTestTestfile.cmake')).text();
  if (!registered.includes(WINDOWS_ONLY))
    throw new Error(`tests/graph-lite/CMakeLists.txt registers no ${WINDOWS_ONLY} on Windows`);
}

/**
 * The dev build and its suite on macOS or Windows: the hosts where the FSEvents watcher, the
 * launchd pack, the named pipes and each system's linker are what the tests run against.
 */
async function devSuite(kind: 'windows-dev' | 'macos-dev', parts: Part[]): Promise<void> {
  const env = await devEnvironment(kind);
  for (const { phase, suite, shard } of parts) {
    const driver = ['bun', 'run', 'scripts/suite-shard.ts', phase, 'dev', shard];
    if (suite === 'platform') driver.push('--platform');
    const options = kind === 'windows-dev' ? WINDOWS_DEV_OPTIONS : MACOS_DEV_OPTIONS;
    if (phase !== 'test')
      await configureDev(kind, join(REPO_ROOT, 'build/dev'), () =>
        stream(['cmake', '--preset', 'dev', ...options], env),
      );
    // The runner is dear: one run names every file that does not compile.
    if (phase === 'build') driver.push('--keep-going');
    await stream(driver, env);
    if (kind === 'windows-dev' && phase === 'build') {
      const objects = await expectWholeThrows(join(REPO_ROOT, 'build/dev'));
      ok(`every exception ${objects} objects throw can be copied`);
    }
  }
}

if (import.meta.main) {
  try {
    const mode = parseArgs(process.argv.slice(2));
    if (mode.kind === 'target') await buildTarget(mode.target, mode.profile);
    else if (mode.kind === 'graph-lite') await buildGraphLite();
    else await devSuite(mode.kind, mode.parts);
  } catch (err) {
    fail(err instanceof Error ? err.message : String(err));
    process.exit(1);
  }
}
