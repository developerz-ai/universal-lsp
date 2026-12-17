/**
 * The libstdc++ clang-tidy parses with. clang takes the newest GCC on the machine,
 * and the pinned clang-tidy cannot read the headers of one released years after it:
 * on such a box every file failed inside <bits/...>, so nobody ran it before a push.
 */
import { existsSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './cmd.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { scratchDir } from './scratch.ts';

/** The headers the code leans on hardest, and the first to outgrow an old clang. */
const PROBE =
  '#include <algorithm>\n#include <functional>\n#include <memory>\n#include <ranges>\n' +
  '#include <stop_token>\n#include <string>\n#include <unordered_map>\nint main() {}\n';

/**
 * Reads a GCC-built precompiled header as the header it was built from. A dev tree GCC
 * compiled keeps GCC's `.gch` beside each `-include`d cmake_pch.hxx; clang cannot read one,
 * and the tree's `-Werror -Winvalid-pch` made that an error in every file whose flags came
 * from such a target. CI's tidy tree builds no header, so it parses the text, as this does.
 */
export const IGNORE_GCC_PCH = '--extra-arg=-Wno-ignored-gch';

export class TidyGccError extends Error {}

/** Can the pinned clang-tidy parse the standard library it finds with `args`? */
async function parses(args: string[]): Promise<boolean> {
  using scratch = scratchDir('ulsp-tidy-gcc-');
  const file = join(scratch.dir, 'probe.cpp');
  await Bun.write(file, PROBE);
  const checks = '--checks=-*,llvm-namespace-comment';
  return (await run([PINNED_CLANG_TIDY, checks, ...args, file, '--', '-std=c++20'])).code === 0;
}

/** GCC installations with a C++ library, newest first. */
export function gccInstalls(root: string, machine: string): string[] {
  const dir = `${root}/usr/lib/gcc/${machine}`;
  if (!existsSync(dir)) return [];
  return readdirSync(dir)
    .filter((version) => /^\d+$/.test(version) && existsSync(`${root}/usr/include/c++/${version}`))
    .sort((a, b) => Number(b) - Number(a))
    .map((version) => `${dir}/${version}`);
}

/**
 * The clang-tidy arguments that make it read a standard library it can parse: none
 * when its own choice works (CI's image), else the newest installed GCC that does.
 */
export async function gccArgs(
  installs: () => Promise<string[]> = async () =>
    gccInstalls('', (await run(['g++', '-dumpmachine'])).stdout.trim()),
  works: (args: string[]) => Promise<boolean> = parses,
): Promise<string[]> {
  if (process.platform !== 'linux' || (await works([]))) return [];
  const found = await installs();
  for (const dir of found) {
    const args = [`--extra-arg=--gcc-install-dir=${dir}`];
    if (await works(args)) return args;
  }
  throw new TidyGccError(
    `${PINNED_CLANG_TIDY} cannot parse the C++ library of any GCC here ` +
      `(${found.join(', ') || 'none installed'}), so it would fail on every file. ` +
      'Fix: sudo apt install g++-13',
  );
}
