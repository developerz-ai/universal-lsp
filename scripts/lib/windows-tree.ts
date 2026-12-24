/**
 * A CMake project configured for Windows on any machine with clang: for the tests of what the
 * build does there. Good as far as an object; to link takes the SDK. Test support.
 */
import { run } from './cmd.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';

/** The clangs beside the pinned clang-tidy. */
const C = PINNED_CLANG_TIDY.replace('-tidy', '');
export const CLANG = PINNED_CLANG_TIDY.replace('clang-tidy', 'clang++');

export const canConfigureWindows = () =>
  [C, CLANG, 'cmake', 'ninja'].every((tool) => Bun.which(tool) !== null);

/** Configures `dir`, whose build tree is `dir`/build, as a Debug build; `options` go last. */
export async function configureWindows(dir: string, options: readonly string[] = []) {
  const settings: Record<string, string> = {
    CMAKE_SYSTEM_NAME: 'Windows',
    CMAKE_BUILD_TYPE: 'Debug',
    CMAKE_TRY_COMPILE_TARGET_TYPE: 'STATIC_LIBRARY',
    CMAKE_CXX_STANDARD: '20',
    // Windows needs one, and no fixture has a resource.
    CMAKE_RC_COMPILER: Bun.which('true') ?? '',
  };
  for (const [language, compiler] of [
    ['C', C],
    ['CXX', CLANG],
  ]) {
    settings[`CMAKE_${language}_COMPILER`] = compiler as string;
    settings[`CMAKE_${language}_COMPILER_TARGET`] = 'x86_64-pc-windows-msvc';
    settings[`CMAKE_${language}_COMPILER_WORKS`] = '1';
    settings[`CMAKE_${language}_COMPILER_LAUNCHER`] = '';
  }
  const set = Object.entries(settings).map(([name, value]) => `-D${name}=${value}`);
  await must(['cmake', '-G', 'Ninja', '-S', dir, '-B', `${dir}/build`, ...set, ...options]);
  return `${dir}/build`;
}

/** Runs `argv` and throws what it printed when it fails. */
export async function must(argv: string[]): Promise<void> {
  const done = await run(argv);
  if (done.code !== 0) throw new Error(`${argv.join(' ')}:\n${done.stdout}${done.stderr}`);
}
