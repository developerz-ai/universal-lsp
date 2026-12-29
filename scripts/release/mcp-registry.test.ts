import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

/** mcp-registry.yml's publishing step, run as written, on a `gh` and a publisher that are stubs. */
const workflow = Bun.YAML.parse(
  await Bun.file(`${REPO_ROOT}/.github/workflows/mcp-registry.yml`).text(),
) as { jobs: { publish: { steps: Array<{ name?: string; run?: string }> } } };
const script = workflow.jobs.publish.steps.find((step) => step.name === 'Publish')?.run ?? '';

/** The step at `tag`, when the release's server.json says `version`. */
async function publish(tag: string, version: string, publishExit = 0) {
  using scratch = scratchDir('ulsp-mcp-registry-');
  const stub = async (name: string, body: string) => {
    await Bun.write(`${scratch.dir}/${name}`, `#!/bin/sh\n${body}\n`);
    chmodSync(`${scratch.dir}/${name}`, 0o755);
  };
  await stub(
    'gh',
    `echo "gh $*" >>"${scratch.dir}/calls"
printf '{"version":"${version}"}' >"${scratch.dir}/server.json"`,
  );
  await stub(
    'mcp-publisher',
    `echo "publisher $1 $2" >>"${scratch.dir}/calls"
[ "$1" != publish ] || exit ${publishExit}`,
  );
  const done = await run(['bash', '-e', '-c', script], scratch.dir, {
    ...process.env,
    PATH: `${scratch.dir}:${process.env.PATH}`,
    RUNNER_TEMP: scratch.dir,
    GITHUB_REPOSITORY: 'owner/repo',
    TAG: tag,
  });
  const log = Bun.file(`${scratch.dir}/calls`);
  return { code: done.code, calls: (await log.exists()) ? await log.text() : '' };
}

describe('mcp-registry.yml', () => {
  it("publishes the release's server.json, after the login", async () => {
    const { code, calls } = await publish('v1.5.2', '1.5.2');
    expect(code).toBe(0);
    expect(calls.trim().split('\n')).toEqual([
      expect.stringMatching(
        /^gh release download v1\.5\.2 --repo owner\/repo --pattern server\.json/,
      ),
      'publisher login github-oidc',
      'publisher publish --skip-existing',
    ]);
  });

  it('fails when the registry refuses', async () => {
    expect((await publish('v1.5.2', '1.5.2', 1)).code).not.toBe(0);
  });

  it('publishes no version but the tag', async () => {
    const { code, calls } = await publish('v1.5.2', '1.5.1');
    expect(code).not.toBe(0);
    expect(calls).not.toContain('publisher');
  });

  it('takes a stable engine tag only', async () => {
    for (const tag of ['1.5.2', 'v2.0.0-beta.1', 'graph-lite-v0.3.0']) {
      const { code, calls } = await publish(tag, tag.replace(/^v/, ''));
      expect({ tag, failed: code !== 0, calls }).toEqual({ tag, failed: true, calls: '' });
    }
  });
});
