/** Guard CMake link options against flags rejected by Apple ld. */
import { existsSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const name = 'portable-linker-flags';
export const describe = 'CMake link options work on Apple ld, not only on GNU ld';

const AS_NEEDED = /--as-needed\b/;
const RELR = /\bpack-relative-relocs\b/;
const SKIP_DIR = /(^|\/)(?:build|node_modules|\.git)\//;

type Command = { name: string; args: string; start: number; end: number; argsLine: number };

/** Scan invocations, keeping quoted and bracket arguments opaque to the parser. */
function commands(source: string): Command[] {
  const result: Command[] = [];
  let i = 0;
  let line = 0;
  const advance = (end: number) => {
    for (; i < end; i += 1) if (source[i] === '\n') line += 1;
  };
  const bracketEnd = (at: number): number | undefined => {
    const match = /^\[(=*)\[/.exec(source.slice(at));
    if (!match) return undefined;
    const close = `]${match[1]}]`;
    const end = source.indexOf(close, at + match[0].length);
    return end < 0 ? source.length : end + close.length;
  };
  const skipSpaceAndComments = () => {
    while (i < source.length) {
      if (/\s/.test(source[i] ?? '')) advance(i + 1);
      else if (source[i] === '#') {
        const end = bracketEnd(i + 1);
        if (end !== undefined) advance(end);
        else {
          const newline = source.indexOf('\n', i);
          advance(newline < 0 ? source.length : newline);
        }
      } else break;
    }
  };
  while (i < source.length) {
    skipSpaceAndComments();
    const match = /^[A-Za-z_][A-Za-z0-9_]*/.exec(source.slice(i));
    if (!match) {
      advance(i + 1);
      continue;
    }
    const name = match[0].toLowerCase();
    const start = line;
    advance(i + match[0].length);
    skipSpaceAndComments();
    if (source[i] !== '(') continue;
    advance(i + 1);
    const argsLine = line;
    let depth = 1;
    let args = '';
    while (i < source.length && depth > 0) {
      const ch = source[i];
      if (ch === '#') {
        const before = i;
        const end = bracketEnd(i + 1);
        if (end !== undefined) advance(end);
        else {
          const newline = source.indexOf('\n', i);
          advance(newline < 0 ? source.length : newline);
        }
        args += source.slice(before, i).replace(/[^\n]/g, ' ');
      } else if (ch === '"') {
        const before = i;
        advance(i + 1);
        while (i < source.length) {
          if (source[i] === '\\') advance(Math.min(i + 2, source.length));
          else if (source[i] === '"') {
            advance(i + 1);
            break;
          } else advance(i + 1);
        }
        args += source.slice(before, i);
      } else {
        const end = bracketEnd(i);
        if (end !== undefined) {
          const before = i;
          advance(end);
          args += source.slice(before, i);
        } else {
          if (ch === '(') depth += 1;
          if (ch === ')') depth -= 1;
          if (depth > 0) args += ch;
          advance(i + 1);
        }
      }
    }
    result.push({ name, args, start, end: line, argsLine });
  }
  return result;
}

function isLinkCommand(command: Command): boolean {
  return (
    command.name === 'add_link_options' ||
    command.name === 'target_link_options' ||
    (command.name === 'set' && /^\s*CMAKE_[A-Z0-9_]*LINKER_FLAGS[A-Z0-9_]*\b/i.test(command.args))
  );
}

export function linkOptionLines(lines: string[]): number[] {
  const found = new Set<number>();
  for (const command of commands(lines.join('\n'))) {
    if (isLinkCommand(command)) {
      for (let i = command.start; i <= command.end; i += 1) found.add(i);
    }
  }
  return [...found];
}

/** Only accept conditions whose truth necessarily implies a safe branch. */
function safeCondition(condition: string): boolean {
  const normalized = condition.trim().replace(/\s+/g, ' ');
  if (/\bOR\b/i.test(normalized)) return false;
  return normalized
    .split(/\s+AND\s+/i)
    .some(
      (part) =>
        /^NOT APPLE$/i.test(part.trim()) ||
        /^(?:[A-Z][A-Z0-9]*_)?(?:HAS|HAVE|SUPPORTS?)_PACK_RELATIVE_RELOCS$/i.test(part.trim()),
    );
}

function generatorGate(args: string): boolean {
  const withoutSafeExpressions = args
    .replace(/\$<\$<NOT:\$<PLATFORM_ID:Darwin>>:[^<>]*>/gi, '')
    .replace(
      /\$<\$<BOOL:\$\{(?:[A-Z][A-Z0-9]*_)?(?:HAS|HAVE|SUPPORTS?)_PACK_RELATIVE_RELOCS\}>:[^<>]*>/gi,
      '',
    );
  return !RELR.test(withoutSafeExpressions);
}

type Branch = { condition: string; safe: boolean; first: boolean };
function updateBranches(command: Command, stack: Branch[]): void {
  if (command.name === 'if') {
    stack.push({ condition: command.args, safe: safeCondition(command.args), first: true });
  } else if (command.name === 'elseif' && stack.length) {
    stack[stack.length - 1] = {
      condition: command.args,
      safe: safeCondition(command.args),
      first: false,
    };
  } else if (command.name === 'else' && stack.length) {
    const previous = stack[stack.length - 1];
    stack[stack.length - 1] = {
      condition: 'else',
      safe: !!previous?.first && /^\s*APPLE\s*$/i.test(previous.condition),
      first: false,
    };
  } else if (command.name === 'endif') stack.pop();
}

export function enclosingConditions(lines: string[]): string[][] {
  const result: string[][] = lines.map(() => []);
  const stack: Branch[] = [];
  let next = 0;
  for (const command of commands(lines.join('\n'))) {
    while (next < command.start) result[next++] = stack.map((branch) => branch.condition);
    updateBranches(command, stack);
    while (next <= command.end && next < result.length)
      result[next++] = stack.map((branch) => branch.condition);
  }
  while (next < result.length) result[next++] = stack.map((branch) => branch.condition);
  return result;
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
    const stack: Branch[] = [];
    for (const command of commands(await Bun.file(`${root}/${file}`).text())) {
      updateBranches(command, stack);
      if (!isLinkCommand(command)) continue;
      // Arguments begin on the command's starting line, possibly after whitespace.
      const argumentLines = command.args.split('\n');
      for (let offset = 0; offset < argumentLines.length; offset += 1) {
        const text = argumentLines[offset] ?? '';
        if (AS_NEEDED.test(text)) {
          findings.push({
            file,
            line: command.argsLine + offset + 1,
            message:
              '`--as-needed` is a GNU ld option: Apple ld rejects it with ' +
              '`ld: unknown options: --as-needed`, and the darwin release link fails. ' +
              'Remove it from the CMake link options. Guard: scripts/lint/portable-linker-flags.ts',
          });
        } else if (
          RELR.test(text) &&
          !stack.some((branch) => branch.safe) &&
          !generatorGate(text)
        ) {
          findings.push({
            file,
            line: command.argsLine + offset + 1,
            message:
              '`-Wl,-z,pack-relative-relocs` is a GNU ld option that Apple ld does not accept. ' +
              'Probe it with check_linker_flag and gate the option on the result, or gate it on ' +
              'NOT APPLE / PLATFORM_ID, or remove it. Guard: scripts/lint/portable-linker-flags.ts',
          });
        }
      }
    }
  }
  return findings;
}
