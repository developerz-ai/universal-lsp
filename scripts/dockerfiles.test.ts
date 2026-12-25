import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/** Every workflow file, discovered: a new one is held to the pin rule without being listed. */
const everyWorkflow: Record<string, string> = {};
for (const file of new Bun.Glob('*.yml').scanSync(`${REPO_ROOT}/.github/workflows`)) {
  everyWorkflow[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
}

describe('Dockerfiles', () => {
  it('pin every base image by digest, as the workflows do their services', async () => {
    // A tag is rebuilt under you; the digest is the bytes that were tested.
    for (const file of [
      'docker/release.Dockerfile',
      'docker/image.Dockerfile',
      'docker/ci.Dockerfile',
    ]) {
      const lines = (await Bun.file(`${REPO_ROOT}/${file}`).text()).split('\n');
      const stages = new Set<string>(['scratch']);
      const from = lines.filter((line) => /^FROM\s/.test(line));
      expect(from.length).toBeGreaterThan(0);
      for (const line of from) {
        const [, image = '', , alias] = line.split(/\s+/);
        if (!stages.has(image)) expect(`${file}: ${image}`).toMatch(/@sha256:[0-9a-f]{64}$/);
        if (alias) stages.add(alias);
      }
    }
    const services = Object.entries(everyWorkflow).flatMap(([file, body]) =>
      [...body.matchAll(/^ {8}image: (\S+)$/gm)].map(([, image = '']) => ({ file, image })),
    );
    expect(services.map(({ file }) => file)).toEqual(['release-build.yml']);
    for (const { image } of services) expect(image).toMatch(/@sha256:[0-9a-f]{64}$/);
  });

  it('the toolchain image installs the bun version the repo pins', async () => {
    const pinned = (await Bun.file(`${REPO_ROOT}/.bun-version`).text()).trim();
    const dockerfile = await Bun.file(`${REPO_ROOT}/docker/ci.Dockerfile`).text();
    expect(dockerfile.match(/^ARG BUN_VERSION=(\S+)$/m)?.[1]).toBe(pinned);
  });

  it('the devcontainer builds the toolchain image, not a toolchain of its own', async () => {
    // One toolchain definition: a second one drifts from CI's clang-format major.
    const dc = await Bun.file(`${REPO_ROOT}/.devcontainer/devcontainer.json`).json();
    expect(dc.build).toEqual({ dockerfile: '../docker/ci.Dockerfile', context: '../docker' });
    expect(dc.image).toBeUndefined();
  });

  it('the release image is scratch and starts the MCP server in runner mode', async () => {
    const lines = (await Bun.file(`${REPO_ROOT}/docker/image.Dockerfile`).text()).split('\n');
    // A command line after the image is ulsp's own; without one it serves MCP.
    expect(lines.filter(Boolean).slice(-2)).toEqual([
      'ENTRYPOINT ["/ulsp"]',
      'CMD ["serve", "--mcp", "--no-daemon"]',
    ]);
    expect(lines.filter((line) => /^FROM\s/.test(line))).toEqual(['FROM scratch']);
    // Nothing is made here: what is in it was compiled, questioned and signed elsewhere.
    expect(lines.filter((line) => /^(?:RUN|ADD)\s/.test(line))).toEqual([]);
  });
});
