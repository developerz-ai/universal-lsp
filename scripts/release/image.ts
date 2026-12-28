#!/usr/bin/env bun
/**
 * Make the container image of a release from its two Linux tarballs, push it, and name it.
 *
 *   bun run scripts/release/image.ts --dist dist --image ghcr.io/<owner>/ulsp --version X.Y.Z [--latest]
 *
 * Nothing is compiled: docker/image.Dockerfile copies the binary in. The image is pushed under
 * its digest alone, and then read back from the registry: the binary of each platform must be,
 * byte for byte, the one in the tarball, and the image must start. Only then does `vX.Y.Z` name
 * it, and `latest` with --latest. A `vX.Y.Z` that is there never moves: a re-run compares it the
 * same way and makes no other.
 *
 * release-build.yml rehearses all of it against a registry of its own (`localhost:5000/ulsp`);
 * release.yml runs it once the release is published.
 *
 * Needs docker with buildx, and a login that may push.
 */
import { createHash } from 'node:crypto';
import { chmodSync, mkdirSync, readFileSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { cli, usageExit } from '../lib/cli.ts';
import { type RunResult, run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { ok } from '../lib/log.ts';
import { scratchDir } from '../lib/scratch.ts';
import type { Target } from './package.ts';

export class ImageError extends Error {}

/** Each platform of the image, as docker calls its CPU, and the release target it is made of. */
export const PLATFORMS: Record<string, Target> = { amd64: 'linux-x64', arm64: 'linux-arm64' };

export interface ImageInput {
  /** Where `ulsp-<target>.tar.gz` lie. */
  dist: string;
  /** The repository, without a tag. */
  image: string;
  version: string;
  /** It is the newest release: `latest` moves to it. */
  latest: boolean;
}

type Run = (argv: string[]) => Promise<RunResult>;

const sha256 = (path: string) => createHash('sha256').update(readFileSync(path)).digest('hex');

export async function publishImage(input: ImageInput, exec: Run = run): Promise<void> {
  const { dist, image, version, latest } = input;
  const sh = async (...argv: string[]) => {
    const { code, stdout, stderr } = await exec(argv);
    if (code !== 0) throw new ImageError(`${argv.join(' ')} exited ${code}: ${stderr || stdout}`);
  };
  /** No only when the registry says so: at anything else, a 5xx or a refused login, stop. */
  const present = async (ref: string) => {
    const { code, stderr } = await exec(['docker', 'buildx', 'imagetools', 'inspect', ref]);
    if (code === 0) return true;
    if (/: not found$|manifest unknown/im.test(stderr.trim())) return false;
    throw new ImageError(`cannot ask the registry for ${ref}: ${stderr.trim()}. Re-run this job.`);
  };
  const platforms = Object.keys(PLATFORMS)
    .map((cpu) => `linux/${cpu}`)
    .join(',');
  using scratch = scratchDir('ulsp-image-');

  const context = join(scratch.dir, 'context');
  for (const [cpu, target] of Object.entries(PLATFORMS)) {
    mkdirSync(join(context, cpu), { recursive: true });
    const name = `ulsp-${target}`;
    const into = ['-C', join(context, cpu), '--strip-components=2', `${name}/bin/ulsp`];
    await sh('tar', '-xzf', join(dist, `${name}.tar.gz`), ...into);
  }
  const cache = join(context, 'root', 'cache');
  mkdirSync(cache, { recursive: true });
  // Not mkdir's own mode: the umask takes from that.
  chmodSync(cache, 0o1777);

  const named = `${image}:v${version}`;
  const made = await present(named);
  let ref = named;
  if (!made) {
    const metadata = join(scratch.dir, 'metadata.json');
    await sh(
      ...['docker', 'buildx', 'build', '-f', `${REPO_ROOT}/docker/image.Dockerfile`],
      ...['--platform', platforms, '--provenance=false', '--metadata-file', metadata],
      ...['--output', `type=image,name=${image},push-by-digest=true,name-canonical=true,push=true`],
      context,
    );
    const { 'containerimage.digest': digest } = JSON.parse(readFileSync(metadata, 'utf8')) as {
      'containerimage.digest'?: string;
    };
    if (!digest) throw new ImageError(`docker buildx build named no digest of what it pushed`);
    ref = `${image}@${digest}`;
  }

  const served = join(scratch.dir, 'served');
  const from = join(scratch.dir, 'from');
  mkdirSync(from);
  writeFileSync(join(from, 'Dockerfile'), `FROM ${ref}\n`);
  await sh(
    ...['docker', 'buildx', 'build', '--platform', platforms, '--provenance=false'],
    ...['--output', `type=local,dest=${served}`, from],
  );
  for (const [cpu, target] of Object.entries(PLATFORMS)) {
    const [there, here] = [join(served, `linux_${cpu}`, 'ulsp'), join(context, cpu, 'ulsp')].map(
      sha256,
    );
    if (there !== here)
      throw new ImageError(
        `the ulsp of ${ref} for linux/${cpu} is ${there}, and that of ulsp-${target}.tar.gz ${here}. ` +
          `No tag was placed. A published ${named} never moves: ship the fix as the next patch version`,
      );
    ok(`linux/${cpu}: ${here}, the binary of ulsp-${target}.tar.gz`);
  }
  await sh(`${REPO_ROOT}/docker/smoke.sh`, ref, version);

  const tag = (name: string, of: string) =>
    sh('docker', 'buildx', 'imagetools', 'create', '-t', name, of);
  if (!made) await tag(named, ref);
  if (latest) await tag(`${image}:latest`, named);
  ok(`${named}${made ? ', which was there' : ''}${latest ? `, and ${image}:latest` : ''}`);
}

if (import.meta.main) {
  const usage =
    'bun run scripts/release/image.ts --dist <dir> --image <repository> --version X.Y.Z [--latest]';
  const { values, switches } = cli({
    usage,
    about: 'Make, check and name the container image of a release, from its Linux tarballs.',
    valued: ['--dist', '--image', '--version'],
    switches: ['--latest'],
  });
  const of = (flag: string) => {
    const value = values[flag];
    return value ?? usageExit(`${flag} is missing`, usage);
  };
  await publishImage({
    dist: of('--dist'),
    image: of('--image'),
    version: of('--version'),
    latest: switches.has('--latest'),
  });
}
