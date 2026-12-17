/**
 * A header named for one platform compiles to nothing on the others, and so does
 * a Windows or macOS source.
 *
 * WHY THIS IS MECHANICAL: clang-tidy lints every header by itself, on Linux, so an
 * unguarded `x_win.hpp` fails there on <windows.h>, and a stray `#include` of one
 * breaks a platform the author never builds on. It lints every tracked source on
 * Linux too, whatever CMake compiles where: an unguarded `x_mac.cpp` fails there
 * on <mach-o/dyld.h>. A `*_linux.cpp` is compiled where clang-tidy runs.
 *
 * SCANNED: `*_win`, `*_windows`, `*_mac` and `*_linux` headers and `*_win`,
 * `*_windows` and `*_mac` sources under graph-lite/, engine/, analysis/, daemon/,
 * cli/ and tests/. Nothing but comments and the include guard (or `#pragma once`)
 * may stand outside the platform check.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

export const name = 'platform-headers';
export const describe =
  'a *_win, *_windows, *_mac or *_linux header, or a *_win, *_windows or *_mac source, is empty on other platforms';

const ROOTS = '{graph-lite,engine,analysis,daemon,cli,tests}';
const SCAN = [
  `${ROOTS}/**/*_{win,windows,mac,linux}.{h,hpp}`,
  `${ROOTS}/**/*_{win,windows,mac}.cpp`,
];
const MACRO: Record<string, string> = {
  win: '_WIN32',
  windows: '_WIN32',
  mac: '__APPLE__',
  linux: '__linux__',
};

/** The line of `text` that other platforms would compile, or null. */
export function unguardedLine(text: string, macro: string): number | null {
  const check = new RegExp(
    `^#\\s*(?:ifdef\\s+${macro}|if\\s+defined\\s*\\(?\\s*${macro}\\s*\\)?)$`,
  );
  let guard: string | undefined;
  /** Open conditionals; the index of the platform check among them, or -1. */
  let depth = 0;
  let inside = -1;
  for (const [at, raw] of stripComments(text).entries()) {
    const line = raw.trim();
    if (line === '') continue;
    if (inside >= 0) {
      if (/^#\s*if/.test(line)) depth += 1;
      // An #else of the check itself is what the other platforms compile.
      else if (/^#\s*el/.test(line) && depth === inside) return at + 1;
      else if (/^#\s*endif/.test(line)) {
        depth -= 1;
        if (depth < inside) inside = -1;
      }
      continue;
    }
    if (check.test(line)) {
      depth += 1;
      inside = depth;
      continue;
    }
    const opened = /^#\s*ifndef\s+(\w+)$/.exec(line)?.[1];
    if (guard === undefined && opened !== undefined) {
      guard = opened;
      depth += 1;
      continue;
    }
    if (/^#\s*pragma\s+once$/.test(line) || line === `#define ${guard}`) continue;
    if (/^#\s*endif$/.test(line)) {
      depth -= 1;
      continue;
    }
    return at + 1;
  }
  return null;
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  const files = SCAN.flatMap((glob) => [...new Glob(glob).scanSync({ cwd: root })]);
  for (const file of files.sort()) {
    const macro = MACRO[/_([a-z]+)\.(?:h|hpp|cpp)$/.exec(file)?.[1] ?? ''] as string;
    const line = unguardedLine(await Bun.file(`${root}/${file}`).text(), macro);
    if (line !== null)
      findings.push({
        file,
        line,
        message:
          `this line is outside \`#if defined(${macro})\`, so every other platform compiles it. ` +
          'Move it inside: only the include guard and comments stay out.',
      });
  }
  return findings;
}
