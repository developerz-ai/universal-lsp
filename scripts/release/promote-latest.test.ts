import { describe, expect, it } from 'bun:test';
import { chmodSync, mkdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

const IMAGE = 'ghcr.io/o/ulsp';
const INSPECT = `buildx imagetools inspect ${IMAGE}:v1.2.0`;

/**
 * promote-latest.sh against a fake `bun` that names v1.2.0 the target, and a fake `docker`
 * whose registry answers an `inspect` of v1.2.0 with `registry`, and of any other tag with an
 * error no branch of the script expects. Returns the exit code and every docker call.
 */
async function promote(registry: 'present' | 'absent' | 'down') {
  using scratch = scratchDir('ulsp-promote-');
  const dir = scratch.dir;
  const log = join(dir, 'docker.log');
  mkdirSync(join(dir, 'bin'));
  mkdirSync(join(dir, 'docker'));
  const inspect = {
    present: 'exit 0',
    absent: 'echo "ERROR: ghcr.io/o/ulsp:v1.2.0: not found" >&2; exit 1',
    down: 'echo "ERROR: unexpected status from HEAD request: 503 Service Unavailable" >&2; exit 1',
  }[registry];
  const scripts = {
    'bin/docker': [
      '#!/bin/sh',
      `echo "$*" >> "${log}"`,
      'case "$*" in',
      `  "${INSPECT}") ${inspect} ;;`,
      '  *inspect*) echo "fake registry: no answer for $*" >&2; exit 7 ;;',
      'esac',
      '',
    ].join('\n'),
    'bin/bun': '#!/bin/sh\necho v1.2.0\n',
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

describe('moving latest', () => {
  it('smokes the image, then retags it', async () => {
    const { code, calls } = await promote('present');
    expect({ code, calls }).toEqual({
      code: 0,
      calls: [
        INSPECT,
        `smoke ${IMAGE}:v1.2.0 1.2.0`,
        `buildx imagetools create -t ${IMAGE}:latest ${IMAGE}:v1.2.0`,
      ],
    });
  });

  it('skips only when the registry says the image is not there: its own run promotes it', async () => {
    const { code, out, calls } = await promote('absent');
    expect(code).toBe(0);
    expect(out).toContain('has no image yet');
    expect(calls).toEqual([INSPECT]);
  });

  it('fails, to be re-run, when the registry does not answer: latest must not stay stale', async () => {
    const { code, out, calls } = await promote('down');
    expect(code).not.toBe(0);
    expect(out).toContain('::error::');
    expect(out).toContain('Re-run this job');
    expect(calls).toEqual([INSPECT]);
  });
});
