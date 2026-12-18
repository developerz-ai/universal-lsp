#!/usr/bin/env bun
import type { CompileCommand } from './lib/compile-commands.ts';
/**
 * Audits the asan build's compile_commands.json (scripts/lib/sanitizer-commands.ts):
 * clang everywhere, no -fno-sanitize group holding `function`, every grammar
 * scanner force-including its create() prototype. Run after `cmake --preset asan`,
 * by bin/check and by CI's asan job.
 *
 * Without the database: CI fails (the configure step above must have written
 * it); a local run says so and skips, since only the full gate configures asan.
 */
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok, warn } from './lib/log.ts';
import { auditCompileCommands } from './lib/sanitizer-commands.ts';

const database = `${REPO_ROOT}/build/asan/compile_commands.json`;
const file = Bun.file(database);
if (!(await file.exists())) {
  const why = `${database} is missing — run \`cmake --preset asan\` first`;
  if (process.env.CI) {
    fail(why);
    process.exit(1);
  }
  warn(`skipped: ${why}`);
  process.exit(0);
}
const commands = (await file.json()) as CompileCommand[];
const problems = auditCompileCommands(commands);
if (problems.length === 0) {
  ok(`${commands.length} asan compile commands keep -fsanitize=function; scanners prototyped`);
  process.exit(0);
}
for (const p of problems) fail(p);
process.exit(1);
