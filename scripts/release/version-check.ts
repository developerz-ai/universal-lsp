#!/usr/bin/env bun
/**
 * One version, said in several places, proven equal before anything ships:
 *
 *   the tag (vX.Y.Z)  ==  engine/include/engine/version.h  ==  CMake project()
 *                     ==  what the built binary prints for `ulsp --version`
 *
 * A `graph-lite-vX.Y.Z` tag is checked against graph-lite/include/graph-lite.h.
 * Outside a release the same agreement, release-please manifest included, is the
 * `version-sync` guard (scripts/lint/version-sync.ts).
 *
 * A release whose tag and binary disagree is permanent — the tag is immutable and
 * consumers pin by it — so release.yml runs this against every built target.
 *
 *   bun run scripts/release/version-check.ts [--tag v0.1.0] [--binary path/to/ulsp]
 */
import { cli } from '../lib/cli.ts';
import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { fail, ok } from '../lib/log.ts';

export const VERSION_HEADER = 'engine/include/engine/version.h';
export const GRAPH_LITE_HEADER = 'graph-lite/include/graph-lite.h';

const SEMVER = /^\d+\.\d+\.\d+$/;

/**
 * The version a header's four `<PREFIX>_VERSION_*` macros spell, after checking
 * they spell the same thing. A trailing comment is allowed: the version string's
 * line ends with the marker the release PR looks for.
 */
export function macroVersion(text: string, prefix: string, file: string): string {
  const macro = (name: string): string => {
    const value = text.match(
      new RegExp(`^#define ${prefix}_VERSION_${name} "?([^"\\s]+)"?(?: /[/*] .*)?$`, 'm'),
    )?.[1];
    if (value === undefined) throw new Error(`${file}: no ${prefix}_VERSION_${name} macro`);
    return value;
  };
  const parts = `${macro('MAJOR')}.${macro('MINOR')}.${macro('PATCH')}`;
  const str = macro('STRING');
  if (parts !== str) {
    throw new Error(
      `${file}: ${prefix}_VERSION_STRING is "${str}" but MAJOR.MINOR.PATCH spell ${parts} — set all four together`,
    );
  }
  return str;
}

/** The engine header's version string. */
export const headerVersion = (text: string): string => macroVersion(text, 'ULSP', VERSION_HEADER);

/** `VERSION` of the root `project()` call. */
export function cmakeProjectVersion(text: string): string {
  const version = text.match(/project\(\s*universal-lsp\s+VERSION\s+(\S+)/)?.[1];
  if (version === undefined) {
    throw new Error('CMakeLists.txt: no `project(universal-lsp VERSION …)`');
  }
  return version;
}

/**
 * A `graph-lite-vX.Y.Z` tag against the library's own header. Empty means the tag
 * names the version in the tree.
 */
export function graphLiteTagProblems(tag: string, header: string): string[] {
  return tag === `graph-lite-v${header}`
    ? []
    : [
        `tag is ${tag} but graph-lite is ${header} — the tag must be graph-lite-v${header}; releases are tagged by merging the release PR, never by hand`,
      ];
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
  const { values } = cli({
    usage: 'bun run scripts/release/version-check.ts [--binary <ulsp>] [--tag <tag>]',
    about: 'Do the version header, the manifests, a built binary and a release tag agree?',
    valued: ['--binary', '--tag'],
  });
  const binaryPath = values['--binary'];
  let binary: string | undefined;
  if (binaryPath !== undefined) {
    const res = await run([binaryPath, '--version']);
    if (res.code !== 0) {
      fail(`${binaryPath} --version exited ${res.code}: ${res.stderr.trim()}`);
      process.exit(1);
    }
    binary = res.stdout;
  }
  const tag = values['--tag'];
  if (tag?.startsWith('graph-lite-v')) {
    const header = macroVersion(
      await Bun.file(`${REPO_ROOT}/${GRAPH_LITE_HEADER}`).text(),
      'GRAPH_LITE',
      GRAPH_LITE_HEADER,
    );
    const problems = graphLiteTagProblems(tag, header);
    for (const problem of problems) fail(problem);
    if (problems.length > 0) process.exit(1);
    ok(`graph-lite ${header}: header and tag agree`);
    process.exit(0);
  }
  const versions: Versions = {
    header: headerVersion(await Bun.file(`${REPO_ROOT}/${VERSION_HEADER}`).text()),
    cmake: cmakeProjectVersion(await Bun.file(`${REPO_ROOT}/CMakeLists.txt`).text()),
    tag,
    binary,
  };
  const problems = versionProblems(versions);
  for (const problem of problems) fail(problem);
  if (problems.length > 0) process.exit(1);
  ok(
    `version ${versions.header}: header, CMake${versions.tag ? ', tag' : ''}${binary ? ', binary' : ''} agree`,
  );
}
