/**
 * Tests never sleep (docs/standards/testing.md, "Never `sleep()` in a test").
 * A real wait tests the host's scheduler: under load it coalesces and the suite
 * goes red for nothing, and at rest it is time every run pays. Inject the
 * clock (`core::FakeClock`) and advance it, or wait on the event itself.
 *
 * SCANNED: C/C++ sources under tests/ and graph-lite/tests/, comments stripped.
 * ALLOWED: ALLOWLIST below pins each file AND the exact waits it holds, with
 * the reason it has no event to wait on: a second wait, or a different one in
 * place of the pinned one, fails like a wait anywhere else. A directory is
 * never allowlisted.
 * Matched over the whole stripped file, so a call split across lines counts.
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

/** Repo-relative files that may wait on the wall clock: the exact calls, in order, and why. */
export const ALLOWLIST: Record<string, { calls: string[]; reason: string }> = {
  // The one cross-process poll: another process's state (a socket file, a
  // status field) has no event this process can block on.
  'tests/engine/daemon/repo_fixture.hpp': {
    calls: ['sleep_for'],
    reason: 'test::wait_until polls another process',
  },
  // The quiet window IS the measurement: does the idle daemon wake at all.
  'tests/engine/daemon/idle_test.cpp': {
    calls: ['::poll(nullptr, 0,'],
    reason: 'measures wake-ups over a real quiet window',
  },
};

const SLEEPS: RegExp[] = [
  /\b(sleep_for|sleep_until)\s*\(/g,
  /(?<![.\w>])((?:::)?(?:usleep|nanosleep|sleep|Sleep|SleepEx))\s*\(/g,
  // poll() on no descriptors is a sleep spelled differently.
  /(?<![.\w>])((?:::)?poll\s*\(\s*(?:nullptr|NULL|0)\s*,\s*0\s*,)/g,
];

/** Every wall-clock wait in `text` (comments already stripped): its call and 1-based line. */
export function waits(text: string): Array<{ call: string; line: number }> {
  const found: Array<{ call: string; line: number; at: number }> = [];
  for (const re of SLEEPS) {
    for (const match of text.matchAll(re)) {
      const at = match.index ?? 0;
      const line = text.slice(0, at).split('\n').length;
      found.push({ call: match[1].replace(/\s+/g, ' '), line, at });
    }
  }
  return found.sort((x, y) => x.at - y.at).map(({ call, line }) => ({ call, line }));
}

export const name = 'no-test-sleep';
export const describe = 'tests/ never sleep: inject the clock or wait on the event';

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for (const scan of SCANS) {
    for await (const rel of new Glob(scan).scan({ cwd: root })) {
      const text = stripComments(await Bun.file(`${root}/${rel}`).text()).join('\n');
      const found = waits(text);
      const pinned = ALLOWLIST[rel]?.calls ?? [];
      const calls = found.map((w) => w.call);
      if (calls.length === pinned.length && calls.every((c, i) => c === pinned[i])) continue;
      for (const { call, line } of found) {
        findings.push({
          file: rel,
          line,
          message:
            `\`${call}\` waits on the wall clock in a test` +
            (pinned.length > 0 ? ` (ALLOWLIST pins only: ${pinned.join(', ')})` : '') +
            '. Drive a core::FakeClock, or block on the event itself (future, pipe, ' +
            'condition variable). Guard: scripts/lint/no-test-sleep.ts',
        });
      }
    }
  }
  return findings;
}
