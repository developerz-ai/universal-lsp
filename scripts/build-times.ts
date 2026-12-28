#!/usr/bin/env bun
/**
 * Where compile time goes.
 *
 *   bin/dev build-times [N] [preset]   the N slowest compiles in build/<preset>
 *                                      (default 15, dev): every object's most
 *                                      recent compile, whichever build ran it
 *   bin/dev build-times [N] --trace    rebuild the `trace` preset (clang
 *                                      -ftime-trace) and rank headers by the
 *                                      parse time they cost across the build
 *
 * Read the first when a build feels slow; reach for --trace when the slow unit
 * is slow because of what it includes.
 */
import { existsSync, rmSync } from 'node:fs';

import { lockBuild } from './lib/build-turn.ts';
import { cli, usageExit } from './lib/cli.ts';
import { has, runOrThrow } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, step } from './lib/log.ts';
import { parseNinjaLog, slowestCompiles } from './lib/ninja-log.ts';
import { presetNames } from './lib/presets.ts';
import { clearTraces, summariseTraces, traceFiles } from './lib/time-trace.ts';

const USAGE = 'bin/dev build-times [N] [preset | --trace]';
const { args: positional, switches } = cli({
  usage: USAGE,
  about:
    'The N slowest compiles in build/<preset> (default 15, dev). --trace rebuilds the trace\n' +
    'preset with clang -ftime-trace and ranks headers by what they cost across the build.',
  switches: ['--trace'],
  args: [0, 2],
});
const trace = switches.has('--trace');
const counts = positional.filter((a) => /^\d+$/.test(a));
const names = positional.filter((a) => !/^\d+$/.test(a));
if (counts.length > 1 || names.length > 1 || (trace && names.length > 0)) {
  usageExit('pass one N, and one preset or --trace', USAGE);
}
const n = Number(counts[0] ?? 15);
const preset = trace ? 'trace' : (names[0] ?? 'dev');

const known = await presetNames();
if (!known.includes(preset)) {
  fail(`unknown preset "${preset}" — CMakePresets.json has: ${known.join(', ')}`);
  process.exit(2);
}

const seconds = (ms: number) => `${(ms / 1000).toFixed(2)}s`.padStart(8);

if (trace) {
  if (!(await has('clang++'))) {
    fail('--trace needs clang++ (-ftime-trace is a clang flag). Install: sudo apt install clang');
    process.exit(1);
  }
  // A cache hit compiles nothing and so traces nothing.
  process.env.CCACHE_DISABLE = '1';
  const dir = `${REPO_ROOT}/build/trace`;
  using lock = await lockBuild('trace', 'bin/dev build-times --trace');
  step('Rebuilding the trace preset with clang -ftime-trace');
  await runOrThrow(['cmake', '--preset', 'trace'], REPO_ROOT, lock.fds);
  // With CMake 4.5 clang leaves a trace of that name where cmake was started, in the checkout.
  rmSync(`${REPO_ROOT}/-.json`, { force: true });
  // After the configure, which is what creates the tree on a first run.
  await clearTraces(dir);
  await runOrThrow(['cmake', '--build', '--preset', 'trace', '--clean-first'], REPO_ROOT, lock.fds);

  async function* events() {
    for await (const trace of traceFiles(dir)) yield trace.events;
  }
  const summary = await summariseTraces(events(), n);
  console.log(
    `\n${summary.units} compiles (precompiled headers included) — frontend (parse + instantiate) ` +
      `${seconds(summary.frontendMs).trim()}, backend (codegen) ${seconds(summary.backendMs).trim()}\n`,
  );
  console.log(`${'total'.padStart(8)}  units  header`);
  for (const h of summary.headers) {
    console.log(
      `${seconds(h.ms)}  ${String(h.units).padStart(5)}  ${h.header.replace(`${REPO_ROOT}/`, '')}`,
    );
  }
  console.log(
    '\nPer-compile flame charts: build/trace/**/CMakeFiles/**/*.json in chrome://tracing or ui.perfetto.dev',
  );
  process.exit(0);
}

const log = `${REPO_ROOT}/build/${preset}/.ninja_log`;
if (!existsSync(log)) {
  fail(`no build/${preset}/.ninja_log — build it first: bin/dev build ${preset}`);
  process.exit(1);
}
const edges = parseNinjaLog(await Bun.file(log).text());
const total = edges.reduce((sum, e) => sum + e.ms, 0);
console.log(
  `\nbuild/${preset}: ${edges.length} edges, ${seconds(total).trim()} summed over each ` +
    "output's most recent build — not one invocation\n",
);
for (const e of slowestCompiles(edges, n)) console.log(`${seconds(e.ms)}  ${e.output}`);
console.log(
  '\nA compile served by ccache shows as ~0s. Honest numbers: CCACHE_DISABLE=1 bin/dev build',
);
