/**
 * bin/setup's prerequisite logic, apart from the script so it can be tested:
 * which tools a box needs, when setup may install them, and which clang-format
 * on the box is the major the format gate pins.
 */
import type { RunResult } from './cmd.ts';
import { warn } from './log.ts';

/** The major scripts/format.ts formats with. Its output differs between majors. */
export const CLANG_FORMAT_MAJOR = 18;

export interface Prereq {
  bin: string;
  why: string;
  /** The Ubuntu package that provides `bin`. */
  apt: string;
  required: boolean;
}

/** The binary the pin names. Ubuntu's `clang-format-18` package provides it. */
export const PINNED_CLANG_FORMAT = `clang-format-${CLANG_FORMAT_MAJOR}`;

/**
 * The clang-tidy CI runs (.github/workflows/ci.yml; scripts/ci-parity.test.ts
 * holds the two together). A newer release promotes checks to errors, so the
 * bare `clang-tidy` of a box or a runner image is a different gate.
 */
export const PINNED_CLANG_TIDY = 'clang-tidy-18';

const UBUNTU_SYMBOLIZER = 'llvm-symbolizer-18';

/** The first symbolizer on PATH, in the order the crash decoder accepts them. */
export function resolveSymbolizer(
  which: (bin: string) => string | null = Bun.which,
): string | undefined {
  const candidates = [
    'llvm-symbolizer',
    ...[22, 21, 20, 19].map((major) => `llvm-symbolizer-${major}`),
    UBUNTU_SYMBOLIZER,
  ];
  return candidates.find((bin) => which(bin) !== null);
}

/**
 * What setup checks. Pass the resolved binary names when available; the defaults
 * name the binaries the Ubuntu packages will install when none were found.
 */
export function prereqs(
  clangFormat = PINNED_CLANG_FORMAT,
  symbolizer = UBUNTU_SYMBOLIZER,
  platform = process.platform,
): Prereq[] {
  return [
    { bin: 'cmake', why: 'build system (≥3.24)', apt: 'cmake', required: true },
    { bin: 'ninja', why: 'generator used by every preset', apt: 'ninja-build', required: true },
    { bin: 'g++', why: 'C++20 compiler', apt: 'g++', required: true },
    { bin: 'git', why: 'change detection', apt: 'git', required: true },
    { bin: clangFormat, why: 'the format gate', apt: PINNED_CLANG_FORMAT, required: true },
    {
      bin: PINNED_CLANG_TIDY,
      why: 'static analysis job (CI runs it regardless)',
      apt: PINNED_CLANG_TIDY,
      required: false,
    },
    // Probed by cmake/BuildSpeed.cmake and used when found, never required.
    { bin: 'ccache', why: 'faster rebuilds', apt: 'ccache', required: false },
    { bin: 'mold', why: 'faster links (lld is the fallback)', apt: 'mold', required: false },
    {
      bin: 'valgrind',
      why: 'the query-cost and answer-cost steps of the full gate, and bin/dev profile',
      apt: 'valgrind',
      required: platform === 'linux',
    },
    {
      bin: symbolizer,
      why: 'the Linux crash symbolization tests',
      apt: 'llvm-18',
      required: platform === 'linux',
    },
    // The asan/fuzz presets pin clang and clang++; apt's `clang` package provides both.
    { bin: 'clang', why: 'the asan and fuzz presets', apt: 'clang', required: true },
    { bin: 'clang++', why: 'the asan and fuzz presets', apt: 'clang', required: true },
  ];
}

/** The subprocess calls the install decision makes (`./cmd.ts` in prod). */
export interface Shell {
  has(bin: string): Promise<boolean>;
  run(argv: string[]): Promise<RunResult>;
  runOrThrow(argv: string[]): Promise<void>;
}

export async function missingRequired(prereqs: Prereq[], sh: Shell): Promise<Prereq[]> {
  const missing: Prereq[] = [];
  for (const p of prereqs) if (p.required && !(await sh.has(p.bin))) missing.push(p);
  return missing;
}

/**
 * A box with apt and passwordless sudo (a developerz.ai fleet VM, CI) gets the
 * missing REQUIRED packages installed — the same packages CI's workflows install.
 * Anywhere else nothing is installed and setup's report names the command.
 * Returns the packages it installed, `[]` when it installed nothing.
 */
export async function installMissing(missing: Prereq[], sh: Shell): Promise<string[]> {
  if (missing.length === 0 || !(await sh.has('apt-get')) || !(await sh.has('sudo'))) return [];
  if ((await sh.run(['sudo', '-n', 'true'])).code !== 0) return [];
  const pkgs = [...new Set(missing.map((p) => p.apt))];
  // A refresh that misses one index (a mirror dropping a Packages.xz exits 100) is not
  // the failure: the lists on disk still resolve these packages. The install below is
  // the step that must succeed, and it exits setup loudly when it cannot.
  const update = await sh.run(['sudo', '-n', 'apt-get', 'update', '-qq']);
  if (update.code !== 0) {
    const why = update.stderr.trim().split('\n').at(-1) ?? '';
    warn(`apt-get update exited ${update.code} (${why}); installing from the lists on disk`);
  }
  await sh.runOrThrow([
    'sudo',
    '-n',
    'env',
    'DEBIAN_FRONTEND=noninteractive',
    'apt-get',
    'install',
    '-y',
    '-qq',
    ...pkgs,
  ]);
  return pkgs;
}

/**
 * `null` when `clang-format --version` output is the pinned major; otherwise the
 * fix. An older Ubuntu's `clang-format` package (22.04 ships 14) passes the
 * presence check but the format gate refuses it.
 */
export function clangFormatMismatch(versionOutput: string): string | null {
  const major = Number(versionOutput.match(/version (\d+)/)?.[1] ?? 0);
  if (major === CLANG_FORMAT_MAJOR) return null;
  return (
    `is version ${major}, the format gate pins ${CLANG_FORMAT_MAJOR}. ` +
    `Install: sudo apt install ${PINNED_CLANG_FORMAT} (found on PATH by name, no env needed)`
  );
}

export interface ClangFormatProbe {
  /** The first candidate that is on PATH and is the pinned major; `null` when none is. */
  bin: string | null;
  /** One `<bin>: <why not>` per candidate passed over, in probe order. */
  rejected: string[];
}

/**
 * The ONE place the format gate, bin/setup and the doctor decide which
 * clang-format to run. Probe order: `clang-format-18`, then `$CLANG_FORMAT`,
 * then bare `clang-format` — each accepted only at the pinned major.
 *
 * The pinned name goes first because a box's default `clang-format` drifts ahead
 * (22 on a current Ubuntu) while `clang-format-18` sits installed beside it; the
 * gate used to refuse that box until someone exported CLANG_FORMAT.
 */
export async function resolveClangFormat(
  envOverride: string | undefined,
  sh: Pick<Shell, 'has' | 'run'>,
): Promise<ClangFormatProbe> {
  const candidates = [PINNED_CLANG_FORMAT, ...(envOverride ? [envOverride] : []), 'clang-format'];
  const rejected: string[] = [];
  for (const bin of new Set(candidates)) {
    if (!(await sh.has(bin))) {
      rejected.push(`${bin}: not on PATH`);
      continue;
    }
    const mismatch = clangFormatMismatch((await sh.run([bin, '--version'])).stdout);
    if (mismatch === null) return { bin, rejected };
    rejected.push(`${bin}: ${mismatch}`);
  }
  return { bin: null, rejected };
}
