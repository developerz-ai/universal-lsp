/**
 * GNU-only linker options break the macOS release build.
 *
 * WHY THIS IS MECHANICAL: the darwin-arm64 nightly died at the final
 * universal-lsp link with `ld: unknown options: --as-needed`. The option was
 * added to CMake link options without a probe; CMake configure and every Linux
 * lane stayed green. A second GNU-only option,
 * `-Wl,-z,pack-relative-relocs`, is allowed only behind a probe or a platform
 * gate.
 *
 * SCANNED: active lines of CMake modules under `cmake/`, the root
 * `CMakeLists.txt` and nested CMakeLists files that set link options. Comments
 * are stripped first, so a prose warning about the flag is not itself a
 * violation.
 *
 * Fix: remove the option. For relr, probe it with `check_linker_flag` and gate
 * the option on the result, or gate it on `NOT APPLE` / `PLATFORM_ID`.
 */
import { existsSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

export const name = 'portable-linker-flags';
export const describe = 'CMake link options work on Apple ld, not only on GNU ld';

const AS_NEEDED = /--as-needed\b/;
// Both spellings occur: `-Wl,-z,...` in link flags and `LINKER:-z,...` in
// add_link_options. The option name is the same either way.
const RELR = /\bpack-relative-relocs\b/;
const LINK_COMMAND = /\b(?:add_link_options|target_link_options)\s*\(/;
const LINK_FLAG_VAR = /\bset\s*\(\s*CMAKE_[A-Z0-9_]*LINKER_FLAGS[A-Z0-9_]*\b/;
const PLATFORM_GATE =
  /\b(?:APPLE|Darwin|UNIX|WIN32|MSVC|MINGW|CYGWIN|CMAKE_SYSTEM_NAME|PLATFORM_ID)\b/;
// CMake probe results are conventionally named <PREFIX>_HAS_<FLAG>,
// <PREFIX>_HAVE_<FLAG> or <FLAG>_SUPPORTED. Match the prefix, not a fixed suffix.
const PROBE_GATE =
  /\b(?:[A-Z][A-Z0-9]*_)?(?:HAS|HAVE|CHECK|SUPPORT|SUPPORTED|RESULT|WORKS|PROBE|FOUND)(?:_[A-Z0-9]+)+\b|\b(?:CMAKE_REQUIRED_FLAGS|CMAKE_CXX_COMPILER_WORKS)\b/;
// Generated build trees are not source; they can carry fetched dependency CMake.
const SKIP_DIR = /(^|\/)(?:build|node_modules|\.git)\//;

/** CMake comments run from `#` to end of line, but not inside a quoted argument. */
function stripHashComment(line: string): string {
  let quoted = false;
  for (let i = 0; i < line.length; i += 1) {
    const ch = line[i];
    if (ch === '\\' && quoted) {
      i += 1;
      continue;
    }
    if (ch === '"') {
      quoted = !quoted;
      continue;
    }
    if (ch === '#' && !quoted) return line.slice(0, i);
  }
  return line;
}

/** Parenthesis balance of one CMake line, ignoring quoted text. */
function parenDelta(line: string): number {
  let balance = 0;
  let quoted = false;
  for (const ch of line) {
    if (ch === '"') {
      quoted = !quoted;
      continue;
    }
    if (quoted) continue;
    if (ch === '(') balance += 1;
    else if (ch === ')') balance -= 1;
  }
  return balance;
}

/**
 * 0-based indices of lines belonging to a link-option command, including its
 * continuation lines. A bare mention in a probe call or a comment is not one.
 */
export function linkOptionLines(lines: string[]): number[] {
  const found: number[] = [];
  let open = 0;
  lines.forEach((raw, index) => {
    const line = raw.trim();
    if (open === 0) {
      if (LINK_COMMAND.test(line) || LINK_FLAG_VAR.test(line)) {
        found.push(index);
        open = Math.max(0, parenDelta(line));
      }
      return;
    }
    found.push(index);
    open = Math.max(0, open + parenDelta(line));
  });
  return found;
}

/** The conditions of the enclosing `if()` blocks, innermost last, per line. */
export function enclosingConditions(lines: string[]): string[][] {
  const stack: string[] = [];
  return lines.map((raw) => {
    const line = raw.trim();
    const opened = /^if\s*\((.*)\)\s*$/.exec(line);
    if (opened) stack.push(opened[1] ?? '');
    else if (/^elseif\s*\(/.test(line) || /^else\b/.test(line)) {
      if (stack.length > 0) stack[stack.length - 1] = line;
    } else if (/^endif\s*\(/.test(line)) stack.pop();
    return [...stack];
  });
}

function relrIsGated(line: string, conditions: string[]): boolean {
  if (PLATFORM_GATE.test(line) || PROBE_GATE.test(line)) return true;
  return conditions.some(
    (condition) => PLATFORM_GATE.test(condition) || PROBE_GATE.test(condition),
  );
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const files = new Set<string>(
    [
      ...new Glob('cmake/*.cmake').scanSync({ cwd: root }),
      ...new Glob('cmake/**/*.cmake').scanSync({ cwd: root }),
      'CMakeLists.txt',
      ...new Glob('**/CMakeLists.txt').scanSync({ cwd: root }),
    ].filter((file) => !SKIP_DIR.test(file) && existsSync(`${root}/${file}`)),
  );
  const findings: Finding[] = [];
  for (const file of [...files].sort()) {
    const lines = stripComments(await Bun.file(`${root}/${file}`).text()).map(stripHashComment);
    const options = new Set(linkOptionLines(lines));
    const conditions = enclosingConditions(lines);
    lines.forEach((line, index) => {
      if (!options.has(index)) return;
      if (AS_NEEDED.test(line)) {
        findings.push({
          file,
          line: index + 1,
          message:
            '`--as-needed` is a GNU ld option: Apple ld rejects it with ' +
            '`ld: unknown options: --as-needed`, and the darwin release link fails. ' +
            'Remove it from the CMake link options. Guard: scripts/lint/portable-linker-flags.ts',
        });
        return;
      }
      if (RELR.test(line) && !relrIsGated(line, conditions[index] ?? [])) {
        findings.push({
          file,
          line: index + 1,
          message:
            '`-Wl,-z,pack-relative-relocs` is a GNU ld option that Apple ld does not accept. ' +
            'Probe it with check_linker_flag and gate the option on the result, or gate it on ' +
            'NOT APPLE / PLATFORM_ID, or remove it. Guard: scripts/lint/portable-linker-flags.ts',
        });
      }
    });
  }
  return findings;
}
