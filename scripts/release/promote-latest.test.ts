import { describe, expect, it } from 'bun:test';
import { chmodSync, mkdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

const IMAGE = 'ghcr.io/o/ulsp';
const inspect = (tag: string) => `buildx imagetools inspect ${IMAGE}:${tag}`;

/**
 * promote-latest.sh against a fake `bun` that prints `placements`, and a fake `docker` whose
 * registry has the tags `has` and says "not found" of any other; `down`: it answers nothing.
 * Returns the exit code and every docker call.
 */
async function promote(placements: string[], has: string[], down = false) {
  using scratch = scratchDir('ulsp-promote-');
  const dir = scratch.dir;
  const log = join(dir, 'docker.log');
  mkdirSync(join(dir, 'bin'));
  mkdirSync(join(dir, 'docker'));
  const answer = down
    ? 'echo "ERROR: unexpected status from HEAD request: 503 Service Unavailable" >&2; exit 1'
    : 'echo "ERROR: $4: not found" >&2; exit 1';
  const scripts = {
    'bin/docker': [
      '#!/bin/sh',
      `echo "$*" >> "${log}"`,
      'case "$*" in',
      ...has.map((tag) => `  "${inspect(tag)}") exit 0 ;;`),
      `  *inspect*) ${answer} ;;`,
      'esac',
      '',
    ].join('\n'),
    'bin/bun': `#!/bin/sh\nprintf '%s' '${placements.join('\n')}'\n`,
    'docker/smoke.sh': `#!/bin/sh\necho "smoke $*" >> "${log}"\n`,
  };
  for (const [path, text] of Object.entries(scripts)) {
    await Bun.write(join(dir, path), text);
    chmodSync(join(dir, path), 0o755);
  }
  const done = await run(['bash', `${REPO_ROOT}/scripts/release/promote-latest.sh`], dir, {
    PATH: `${dir}/bin:${process.env.PATH}`,
    GITHUB_REPOSITORY_OWNER: 'O',
  });
  let calls: string[] = [];
  try {
    calls = readFileSync(log, 'utf8').trim().split('\n');
  } catch {}
  return { code: done.code, out: done.stdout + done.stderr, calls };
}

describe('naming the image of a published release', () => {
  it('smokes the image of its commit, then gives it the version and latest at once', async () => {
    const { code, calls } = await promote(['v1.2.0 c12 latest'], ['sha-c12']);
    expect({ code, calls }).toEqual({
      code: 0,
      calls: [
        inspect('v1.2.0'),
        inspect('sha-c12'),
        `smoke ${IMAGE}:sha-c12 1.2.0`,
        `buildx imagetools create -t ${IMAGE}:v1.2.0 -t ${IMAGE}:latest ${IMAGE}:sha-c12`,
      ],
    });
  });

  it('never makes a version tag twice: one that is there is what latest moves to', async () => {
    const { code, calls } = await promote(['v1.2.0 c12 latest'], ['v1.2.0', 'sha-c12']);
    expect({ code, calls }).toEqual({
      code: 0,
      calls: [
        inspect('v1.2.0'),
        `smoke ${IMAGE}:v1.2.0 1.2.0`,
        `buildx imagetools create -t ${IMAGE}:latest ${IMAGE}:v1.2.0`,
      ],
    });
  });

  it('names an older release too, and leaves latest to the newest', async () => {
    const lines = ['v1.1.0 c11', 'v1.2.0 c12 latest'];
    const { code, calls } = await promote(lines, ['sha-c11', 'v1.2.0']);
    expect(code).toBe(0);
    expect(calls.filter((call) => call.includes('create'))).toEqual([
      `buildx imagetools create -t ${IMAGE}:v1.1.0 ${IMAGE}:sha-c11`,
      `buildx imagetools create -t ${IMAGE}:latest ${IMAGE}:v1.2.0`,
    ]);
    const again = await promote(lines, ['v1.1.0', 'v1.2.0']);
    expect(again.calls.filter((call) => call.includes('v1.1.0'))).toEqual([inspect('v1.1.0')]);
  });

  it('names nothing while no release is published', async () => {
    const { code, out, calls } = await promote([], ['sha-c12']);
    expect({ code, calls }).toEqual({ code: 0, calls: [] });
    expect(out).toContain('no stable release is published');
  });

  it('skips only when the registry says the image is not there: its own run names it', async () => {
    const { code, out, calls } = await promote(['v1.2.0 c12 latest'], []);
    expect(code).toBe(0);
    expect(out).toContain('v1.2.0 has no image yet');
    expect(calls).toEqual([inspect('v1.2.0'), inspect('sha-c12')]);
  });

  it('fails, to be re-run, when the registry does not answer: latest must not stay stale', async () => {
    const { code, out, calls } = await promote(['v1.2.0 c12 latest'], [], true);
    expect(code).not.toBe(0);
    expect(out).toContain('::error::');
    expect(out).toContain('Re-run this job');
    expect(calls).toEqual([inspect('v1.2.0')]);
  });
});
