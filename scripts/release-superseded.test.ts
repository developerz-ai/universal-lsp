import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

/**
 * A release run that waited for a runner, or was re-run late, may finish after a newer version
 * is out. The step of release.yml's `publish` that stops it, run here against a `gh` that
 * answers with the releases given.
 */
const workflow = Bun.YAML.parse(
  await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text(),
) as { jobs: Record<string, { steps: Array<{ name?: string; run?: string }> }> };
const steps = workflow.jobs.publish?.steps ?? [];
const at = (name: string) => steps.findIndex((step) => step.name === name);
const CHECK = 'No newer stable release is out';

async function publishing(tag: string, published: string[], code = 0) {
  using scratch = scratchDir('ulsp-superseded-');
  await Bun.write(`${scratch.dir}/published`, published.map((t) => `${t}\n`).join(''));
  await Bun.write(`${scratch.dir}/gh`, `#!/bin/sh\ncat "${scratch.dir}/published"\nexit ${code}\n`);
  chmodSync(`${scratch.dir}/gh`, 0o755);
  return await run(['bash', '-c', steps[at(CHECK)]?.run ?? 'exit 99'], REPO_ROOT, {
    ...process.env,
    PATH: `${scratch.dir}:${process.env.PATH}`,
    REF_NAME: tag,
    REPO: 'o/r',
  });
}

describe('a release that finishes after a newer one', () => {
  it('is checked before the draft is published', () => {
    expect(at(CHECK)).toBeGreaterThanOrEqual(0);
    expect(at(CHECK)).toBeLessThan(at('Fill the draft and publish it'));
  });

  it('stays a draft, and the error names the newer one', async () => {
    const late = await publishing('v0.9.0', ['v0.10.0', 'graph-lite-v0.2.2', 'v0.8.1']);
    expect(late.code).toBe(1);
    expect(late.stdout).toContain('v0.10.0 is already published');
  });

  it.each([
    ['v0.10.0', ['v0.9.0', 'graph-lite-v3.0.0']],
    ['v0.1.0', []],
    // Neither of these ever takes "latest".
    ['v0.9.0-beta.1', ['v0.10.0']],
    ['graph-lite-v0.2.0', ['v0.10.0', 'graph-lite-v0.3.0']],
  ])('%s is published over %j', async (tag, published) => {
    expect((await publishing(tag, published)).code).toBe(0);
  });

  it('is not published when the releases cannot be listed', async () => {
    expect((await publishing('v0.10.0', [], 1)).code).not.toBe(0);
  });
});
