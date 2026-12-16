/**
 * A crash file goes into public issues, and it holds the message of an uncaught
 * std::out_of_range, std::length_error or std::logic_error: the standard library's
 * are literals with numbers in them (engine/src/crash/terminate.cpp,
 * message_is_literal). That stays true only while our own throws of those types
 * hold a literal too: one with a path in it would publish the path.
 *
 * SCANNED: the product's C++ (graph-lite/, engine/, analysis/, daemon/, cli/),
 * comments stripped.
 *
 * Fix: throw one of engine/core/error.hpp's types, whose message a crash file
 * withholds; in graph-lite, a literal.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,graph-lite,daemon,cli}/**/*.{cc,cpp,h,hpp}';
const THROW = /\bthrow\s+std::(out_of_range|length_error|logic_error)\s*[({]([^;]*)/g;
const LITERAL = /^\s*(?:"(?:[^"\\]|\\.)*"\s*)+[)}]\s*$/;

export const name = 'std-exception-literals';
export const describe = 'a std::logic_error we throw says a literal: crash files quote it';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for await (const rel of new Glob(SCAN).scan({ cwd: root })) {
    const text = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
    for (const match of text.matchAll(THROW)) {
      if (LITERAL.test(match[2] as string)) continue;
      findings.push({
        file: rel,
        line: text.slice(0, match.index).split('\n').length,
        message:
          `\`std::${match[1]}\` with a message that is not a literal: a crash file quotes it, and ` +
          'crash files are posted in public. Throw a type of engine/core/error.hpp instead. ' +
          'Guard: scripts/lint/std-exception-literals.ts',
      });
    }
  }
  return findings;
}
