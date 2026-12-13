#!/usr/bin/env bun
import { resolve } from 'node:path';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { scratchDir } from './lib/scratch.ts';

const SAMPLES = 'tests/plugins';

interface Counts {
  files: number;
  parse_errors: number;
  unparsed: number;
  failed: number;
}
interface Envelope {
  status: string;
  summary: string;
  data?: { index?: Counts & { languages?: Record<string, Counts> } };
}

const binary = process.argv[2] ?? 'build/release/ulsp';
// Absolute, so the spawn finds it whatever the platform's lookup rules for a
// relative path with a separator (native-build.ts passes build/…/ulsp.exe).
const executable = resolve(REPO_ROOT, binary);
if (!(await Bun.file(executable).exists())) {
  fail(`${binary} not found — build it first: cmake --build --preset release`);
  process.exit(2);
}

// A private cache: the smoke must neither read a stale index nor leave one behind.
using cache = scratchDir('ulsp-grammar-smoke-');
const res = await run([executable, 'init', SAMPLES, '--no-marker', '--json'], REPO_ROOT, {
  ...process.env,
  XDG_CACHE_HOME: cache.dir,
});
if (res.code !== 0) {
  // Bun reports a signal death as 128 + signo, like the shell.
  fail(
    `\`${binary} init ${SAMPLES}\` exited ${res.code}${res.code > 128 ? ` (signal ${res.code - 128})` : ''}. ` +
      'Reproduce one language at a time (copy tests/plugins/<lang> to a temp dir, `ulsp init` it) ' +
      'and run that under gdb; suspect the grammar scanner, not the engine.',
  );
  console.error(res.stderr.trimEnd());
  process.exit(1);
}
const env = JSON.parse(res.stdout) as Envelope;
const index = env.data?.index;
if (env.status !== 'ok' || index === undefined) {
  fail(`init answered status '${env.status}': ${env.summary}`);
  process.exit(1);
}
const bad = Object.entries(index.languages ?? {}).filter(
  ([, c]) => c.failed > 0 || c.unparsed > 0 || c.parse_errors > 0,
);
if (bad.length > 0 || index.files === 0) {
  fail(
    `release build mis-parses plugin samples: ${bad.map(([id, c]) => `${id} ${JSON.stringify(c)}`).join('; ') || 'no files indexed'}. ` +
      'The -O0 goldens pass, so suspect optimisation-only UB in that grammar.',
  );
  process.exit(1);
}
ok(`release build: ${env.summary}`);
