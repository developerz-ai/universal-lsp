#!/usr/bin/env bun
/**
 * One version, said in several places, proven equal before anything ships:
 *
 *   the tag (vX.Y.Z)  ==  engine/include/engine/version.h  ==  CMake project()
 *                     ==  what the built binary prints for `ulsp --version`
 *
 * A release whose tag and binary disagree is permanent — the tag is immutable and
 * consumers pin by it — so release.yml runs this against every built target.
 *
 *   bun run scripts/release/version-check.ts [--tag v0.1.0] [--binary path/to/ulsp]
 */
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';

export const VERSION_HEADER = 'engine/include/engine/version.h';

const SEMVER = /^\d+\.\d+\.\d+$/;

/** The header's version string, after checking the three numeric macros spell the same thing. */
export function headerVersion(text: string): string {
  const macro = (name: string): string => {
    const value = text.match(new RegExp(`^#define ULSP_VERSION_${name} "?([^"\\s]+)"?$`, 'm'))?.[1];
    if (value === undefined) throw new Error(`${VERSION_HEADER}: no ULSP_VERSION_${name} macro`);
    return value;
  };
  const parts = `${macro('MAJOR')}.${macro('MINOR')}.${macro('PATCH')}`;
  const str = macro('STRING');
  if (parts !== str) {
    throw new Error(
      `${VERSION_HEADER}: ULSP_VERSION_STRING is "${str}" but MAJOR.MINOR.PATCH spell ${parts} — set all four together`,
    );
  }
  return str;
}

/** `VERSION` of the root `project()` call. */
export function cmakeProjectVersion(text: string): string {
  const version = text.match(/project\(\s*universal-lsp\s+VERSION\s+(\S+)/)?.[1];
  if (version === undefined) {
    throw new Error('CMakeLists.txt: no `project(universal-lsp VERSION …)`');
  }
  return version;
}

export interface Versions {
  header: string;
  cmake: string;
  /** The pushed tag, e.g. `v0.1.0`. Absent outside a release. */
  tag?: string;
  /** Exact stdout of `ulsp --version`. Absent when no binary was built. */
  binary?: string;
}

/** Every disagreement, each naming the place to fix. Empty means releasable. */
export function versionProblems(v: Versions): string[] {
  const problems: string[] = [];
  if (!SEMVER.test(v.header)) {
    problems.push(`${VERSION_HEADER} says "${v.header}", which is not X.Y.Z`);
  }
  if (v.cmake !== v.header) {
    problems.push(
      `CMakeLists.txt project VERSION is ${v.cmake} but ${VERSION_HEADER} says ${v.header} — bump both`,
    );
  }
  if (v.tag !== undefined && v.tag !== `v${v.header}`) {
    problems.push(
      `tag is ${v.tag} but the engine is ${v.header} — the tag must be v${v.header}; bump the version in a PR first, then tag that commit`,
    );
  }
  // Bare semver and one newline: consumers compare this output byte for byte.
  if (v.binary !== undefined && v.binary !== `${v.header}\n`) {
    problems.push(
      `\`ulsp --version\` printed ${JSON.stringify(v.binary)} but the engine is ${v.header} — the binary was built from another tree`,
    );
  }
  return problems;
}

if (import.meta.main) {
  const arg = (flag: string): string | undefined => {
    const at = process.argv.indexOf(flag);
    if (at === -1) return undefined;
    const value = process.argv[at + 1];
    if (!value) throw new Error(`version-check: ${flag} needs a value`);
    return value;
  };
  const binaryPath = arg('--binary');
  let binary: string | undefined;
  if (binaryPath !== undefined) {
    const res = await run([binaryPath, '--version']);
    if (res.code !== 0) {
      fail(`${binaryPath} --version exited ${res.code}: ${res.stderr.trim()}`);
      process.exit(1);
    }
    binary = res.stdout;
  }
  const versions: Versions = {
    header: headerVersion(await Bun.file(`${REPO_ROOT}/${VERSION_HEADER}`).text()),
    cmake: cmakeProjectVersion(await Bun.file(`${REPO_ROOT}/CMakeLists.txt`).text()),
    tag: arg('--tag'),
    binary,
  };
  const problems = versionProblems(versions);
  for (const problem of problems) fail(problem);
  if (problems.length > 0) process.exit(1);
  ok(
    `version ${versions.header}: header, CMake${versions.tag ? ', tag' : ''}${binary ? ', binary' : ''} agree`,
  );
}
