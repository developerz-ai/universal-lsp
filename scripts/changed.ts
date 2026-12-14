#!/usr/bin/env bun
/** Print the affected-subsystem selection as JSON. CI's `detect` job and the
 *  local `--changed` tier call the SAME computeAffected(), so they cannot drift. */
import { appendFileSync } from 'node:fs';

import { computeAffected, portabilityRunners } from './lib/affected.ts';
import { cli } from './lib/cli.ts';
import { changedFiles } from './lib/git.ts';

cli({
  usage: 'bun run scripts/changed.ts',
  about: 'Print the subsystems the change affects, against $BASE_REF (default origin/main).',
});

const baseRef = process.env.BASE_REF || 'origin/main';
const files = await changedFiles(baseRef);
const affected = computeAffected(files);
// Actions sets it on every run; anywhere else this is not a pull request's CI.
const runners = portabilityRunners(
  affected.subsystems,
  files,
  process.env.GITHUB_EVENT_NAME === 'pull_request',
);

console.log(JSON.stringify({ ...affected, changedFiles: files.length }, null, 2));

// GitHub Actions step outputs, when running in CI. APPEND — $GITHUB_OUTPUT
// accumulates across every step in the job; writing truncates the ones before.
if (process.env.GITHUB_OUTPUT) {
  appendFileSync(
    process.env.GITHUB_OUTPUT,
    `build_needed=${affected.buildNeeded}\nsubsystems=${affected.subsystems.join(',')}\nportability_runners=${JSON.stringify(runners)}\n`,
  );
}
