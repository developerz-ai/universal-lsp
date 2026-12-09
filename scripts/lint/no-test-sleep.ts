/**
 * Tests never sleep (docs/standards/testing.md, "Never `sleep()` in a test").
 * A real wait tests the host's scheduler: under load it coalesces and the suite
 * goes red for nothing, and at rest it is time every run pays. Inject the
 * clock (`core::FakeClock`) and advance it, or wait on the event itself.
 *
 * SCANNED: C/C++ sources under tests/ and graph-lite/tests/, comments stripped.
 * ALLOWED: the files in ALLOWLIST below, path-pinned with the reason each one
 * has no event to wait on. A directory is never allowlisted, so a second wait
 * cannot hide beside the first.
 *
 * Fix: drive a FakeClock, or block on the condition (a future, a pipe, a
 * condition variable with a generous hang-guard timeout). Waiting on another
 * process: `test::wait_until` (tests/engine/daemon/repo_fixture.hpp).
 */
import { Glob } from 'bun';
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { stripComments } from './no-subprocess.ts';

const SCANS = ['tests/**/*.{c,cc,cpp,h,hpp}', 'graph-lite/tests/**/*.{c,cc,cpp,h,hpp}'];

/** Repo-relative files that may wait on the wall clock, and why. */
export const ALLOWLIST: Record<string, string> = {
  // The one cross-process poll: another process's state (a socket file, a
  // status field) has no event this process can block on.
  'tests/engine/daemon/repo_fixture.hpp': 'test::wait_until polls another process',
  // The quiet window IS the measurement: does the idle daemon wake at all.
  'tests/engine/daemon/idle_test.cpp': 'measures wake-ups over a real quiet window',
};

const SLEEPS: RegExp[] = [
  /\b(sleep_for|sleep_until)\s*\(/,
  /(?<![.\w>])((?:::)?(?:usleep|nanosleep|sleep|Sleep|SleepEx))\s*\(/,
  // poll() on no descriptors is a sleep spelled differently.
  /(?<![.\w>])((?:::)?poll\s*\(\s*(?:nullptr|NULL|0)\s*,\s*0\s*,)/,
];

export const name = 'no-test-sleep';
export const describe = 'tests/ never sleep: inject the clock or wait on the event';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for (const scan of SCANS) {
    for await (const rel of new Glob(scan).scan({ cwd: root })) {
      if (rel in ALLOWLIST) continue;
      const code = stripComments(await Bun.file(`${root}/${rel}`).text());
      code.forEach((line, index) => {
        for (const re of SLEEPS) {
          const match = re.exec(line);
          if (!match) continue;
          findings.push({
            file: rel,
            line: index + 1,
            message:
              `\`${match[1]}\` waits on the wall clock in a test. Drive a core::FakeClock, or ` +
              'block on the event itself (future, pipe, condition variable). ' +
              'Guard: scripts/lint/no-test-sleep.ts',
          });
        }
      });
    }
  }
  return findings;
}
