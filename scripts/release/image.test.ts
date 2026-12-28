import { describe, expect, it } from 'bun:test';
import { existsSync, readFileSync, statSync } from 'node:fs';
import { join } from 'node:path';

import { type RunResult, run } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';
import { publishImage } from './image.ts';

const IMAGE = 'ghcr.io/o/ulsp';
const BUILT = `${IMAGE}@sha256:${'d'.repeat(64)}`;
const ok: RunResult = { code: 0, stdout: '', stderr: '' };

interface World {
  /** What the registry has: the binaries of each tag, by platform. */
  tags?: Record<string, { amd64: string; arm64: string }>;
  /** What the registry serves of the image just pushed, in place of what was built. */
  serves?: { amd64: string; arm64: string };
  /** Said to every question about a tag that is not there. */
  absent?: string;
  smoke?: number;
}

/**
 * publishImage over the tarballs of a release whose binaries say `x64` and `arm64`, against a
 * registry that is this function: what it was asked for, and what stopped it.
 */
async function publish(world: World = {}, latest = true) {
  const dist = scratchDir('ulsp-image-test-').dir;
  for (const cpu of ['x64', 'arm64']) {
    await Bun.write(`${dist}/ulsp-linux-${cpu}/bin/ulsp`, cpu);
    await Bun.write(`${dist}/ulsp-linux-${cpu}/LICENSE`, 'x');
    await run(['tar', '-czf', `ulsp-linux-${cpu}.tar.gz`, `ulsp-linux-${cpu}`], dist);
  }
  const calls: string[] = [];
  const pushed: Record<string, { amd64: string; arm64: string }> = {};
  for (const [tag, binaries] of Object.entries(world.tags ?? {}))
    pushed[`${IMAGE}:${tag}`] = binaries;
  const docker = async (argv: string[]): Promise<RunResult> => {
    const said = argv.join(' ');
    const after = (flag: string) => argv[argv.indexOf(flag) + 1] ?? '';
    if (argv[0] === 'tar') return run(argv);
    if (argv[0]?.endsWith('docker/smoke.sh')) {
      calls.push(`smoke ${argv.slice(1).join(' ')}`);
      return { ...ok, code: world.smoke ?? 0, stderr: 'it does not start' };
    }
    if (said.startsWith('docker buildx imagetools inspect ')) {
      const ref = argv.at(-1) as string;
      const stderr = world.absent ?? `ERROR: ${ref}: not found`;
      return ref in pushed ? ok : { code: 1, stdout: '', stderr };
    }
    if (said.startsWith('docker buildx imagetools create ')) {
      calls.push(argv.slice(4).join(' '));
      return ok;
    }
    if (argv.includes('--metadata-file')) {
      expect(after('--platform')).toBe('linux/amd64,linux/arm64');
      expect(after('--output')).toContain(`name=${IMAGE},push-by-digest=true`);
      const context = argv.at(-1) as string;
      const of = (cpu: string) => readFileSync(join(context, cpu, 'ulsp'), 'utf8');
      // Whoever the container runs as writes the index there (docker/image.Dockerfile).
      expect((statSync(join(context, 'root/cache')).mode & 0o7777).toString(8)).toBe('1777');
      pushed[BUILT] = world.serves ?? { amd64: of('amd64'), arm64: of('arm64') };
      const digest = BUILT.split('@')[1];
      await Bun.write(
        after('--metadata-file'),
        JSON.stringify({ 'containerimage.digest': digest }),
      );
      calls.push('push');
      return ok;
    }
    // What the registry serves, unpacked for each platform.
    const context = argv.at(-1) as string;
    const from = readFileSync(join(context, 'Dockerfile'), 'utf8').trim().replace('FROM ', '');
    const dest = after('--output').replace('type=local,dest=', '');
    for (const [cpu, text] of Object.entries(pushed[from] ?? {}))
      await Bun.write(`${dest}/linux_${cpu}/ulsp`, text);
    calls.push(`compare ${from}`);
    return ok;
  };
  const input = { dist, image: IMAGE, version: '1.2.0', latest };
  const error = await publishImage(input, docker).then(
    () => '',
    (e: Error) => e.message,
  );
  expect(existsSync(dist)).toBe(true);
  return { calls, error };
}

describe('the image of a release', () => {
  it('holds the binaries of its tarballs, and has a name only once that is read back', async () => {
    expect(await publish()).toEqual({
      error: '',
      calls: [
        'push',
        `compare ${BUILT}`,
        `smoke ${BUILT} 1.2.0`,
        `-t ${IMAGE}:v1.2.0 ${BUILT}`,
        `-t ${IMAGE}:latest ${IMAGE}:v1.2.0`,
      ],
    });
  });

  it('gets no name when one binary is not the one in the tarball', async () => {
    const { calls, error } = await publish({ serves: { amd64: 'x64', arm64: 'x64' } });
    expect(error).toMatch(/linux\/arm64.*[0-9a-f]{64}.*ulsp-linux-arm64\.tar\.gz.*[0-9a-f]{64}/s);
    expect(calls.filter((call) => call.startsWith('-t'))).toEqual([]);
  });

  it('gets no name when it does not start', async () => {
    const { calls, error } = await publish({ smoke: 1 });
    expect(error).toContain('it does not start');
    expect(calls.filter((call) => call.startsWith('-t'))).toEqual([]);
  });

  it('leaves latest where it is when a newer release is out', async () => {
    const { calls } = await publish({}, false);
    expect(calls.at(-1)).toBe(`-t ${IMAGE}:v1.2.0 ${BUILT}`);
  });

  it('is made once: a re-run finds the version there, reads it back, and moves latest alone', async () => {
    const { calls, error } = await publish({
      tags: { 'v1.2.0': { amd64: 'x64', arm64: 'arm64' } },
    });
    expect({ calls, error }).toEqual({
      error: '',
      calls: [
        `compare ${IMAGE}:v1.2.0`,
        `smoke ${IMAGE}:v1.2.0 1.2.0`,
        `-t ${IMAGE}:latest ${IMAGE}:v1.2.0`,
      ],
    });
    const other = await publish({ tags: { 'v1.2.0': { amd64: 'x64', arm64: 'other' } } });
    expect(other.error).toContain(`${IMAGE}:v1.2.0`);
    expect(other.calls.filter((call) => call.startsWith('-t'))).toEqual([]);
  });

  it('is not made when the registry does not answer: absent is only what it says is', async () => {
    const { calls, error } = await publish({ absent: '503 Service Unavailable' });
    expect(calls).toEqual([]);
    expect(error).toContain('503 Service Unavailable');
  });
});
