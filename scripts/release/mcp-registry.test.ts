import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';

/** mcp-registry.yml's publishing step, run as written, on a `gh` and a publisher that are stubs. */
const parsed = async (name: string) =>
  Bun.YAML.parse(await Bun.file(`${REPO_ROOT}/.github/workflows/${name}`).text());
const workflow = (await parsed('mcp-registry.yml')) as {
  on: Record<string, unknown>;
  jobs: {
    publish: { steps: Array<{ name?: string; run?: string; env?: Record<string, string> }> };
  };
};
const step = workflow.jobs.publish.steps.find(({ name }) => name === 'Publish');

/**
 * The step at `tag`, when the release's server.json says `version`. `made` is the one that was signed,
 * and `signed` what minisign says that the signature is of.
 */
async function publish(
  tag: string,
  version: string,
  {
    publishExit = 0,
    pulled = false as boolean | 'meanwhile' | 'as it is tried',
    made = `{"version":"${version}"}`,
    signed = `ulsp ${tag} SHA256SUMS`,
  } = {},
) {
  using scratch = scratchDir('ulsp-mcp-registry-');
  const stub = async (name: string, body: string) => {
    await Bun.write(`${scratch.dir}/${name}`, `#!/bin/sh\n${body}\n`);
    chmodSync(`${scratch.dir}/${name}`, 0o755);
  };
  const sum = new Bun.CryptoHasher('sha256').update(made).digest('hex');
  // `release download` writes where `--dir` says, and nowhere else.
  await stub(
    'gh',
    `echo "gh $1 $2 $3" >>"${scratch.dir}/calls"
[ "$2" != view ] || { [ -e "${scratch.dir}/tried" ] && echo ${pulled !== false} && exit 0
  [ -e "$RUNNER_TEMP/release" ] && echo ${pulled === true || pulled === 'meanwhile'} || echo ${pulled === true}; exit 0; }
while [ $# -gt 0 ]; do [ "$1" != --dir ] || out=$2; shift; done
mkdir -p "$out"
printf '{"version":"${version}"}' >"$out/server.json"
echo '${sum}  server.json' >"$out/SHA256SUMS"
echo signature >"$out/SHA256SUMS.minisig"`,
  );
  await stub('sleep', `echo "sleep $1" >>"${scratch.dir}/calls"`);
  await stub('minisign', `echo '${signed}'`);
  // `publish` reads the file it is handed, its last argument.
  await stub(
    'mcp-publisher',
    `echo "publisher $*" >>"${scratch.dir}/calls"
[ "$1" = publish ] || exit 0
touch "${scratch.dir}/tried"
for file; do :; done
cp "$file" "${scratch.dir}/published" || exit 9
exit ${publishExit}`,
  );
  const done = await run(['bash', '-e', '-c', step?.run ?? 'exit 99'], scratch.dir, {
    ...process.env,
    PATH: `${scratch.dir}:${process.env.PATH}`,
    RUNNER_TEMP: scratch.dir,
    GITHUB_REPOSITORY: 'owner/repo',
    MINISIGN_PUBKEY: step?.env?.MINISIGN_PUBKEY,
    TAG: tag,
  });
  const read = async (name: string) => {
    const file = Bun.file(`${scratch.dir}/${name}`);
    return (await file.exists()) ? await file.text() : '';
  };
  return { code: done.code, calls: await read('calls'), published: await read('published') };
}

describe('mcp-registry.yml', () => {
  it('lists a stable engine release, once npm has it', async () => {
    type Job = { uses?: string; if?: string; needs?: string | string[] };
    const release = ((await parsed('release.yml')) as { jobs: Record<string, Job> }).jobs;
    const needsOf = (job: Job | undefined) => [job?.needs ?? []].flat();
    const call = release['mcp-registry'];
    expect(call?.uses).toBe('./.github/workflows/mcp-registry.yml');
    expect(needsOf(call)).toEqual(['npm']);
    expect(call?.if).toContain("needs.npm.result == 'success'");
    expect(call?.if).toContain("!contains(github.ref_name, '-')");
    // A release the registry lacks is listed by hand, one from before this job included.
    expect(Object.keys(workflow.on)).toEqual(['workflow_call', 'workflow_dispatch']);
    // Nothing waits for it: a registry that is down holds back no channel.
    expect(Object.values(release).flatMap(needsOf)).not.toContain('mcp-registry');
  });

  it("publishes the release's server.json, after the login", async () => {
    const { code, calls, published } = await publish('v1.5.2', '1.5.2');
    expect(code).toBe(0);
    expect(calls.trim().split('\n')).toEqual([
      'gh release view v1.5.2',
      'gh release download v1.5.2',
      'publisher login github-oidc',
      'gh release view v1.5.2',
      expect.stringMatching(/^publisher publish --skip-existing --retry-timeout 0 \//),
    ]);
    expect(JSON.parse(published)).toEqual({ version: '1.5.2' });
  });

  it('fails when the registry refuses, for as long as npm may take, and asks before every try', async () => {
    const { code, calls } = await publish('v1.5.2', '1.5.2', { publishExit: 1 });
    expect(code).toBe(1);
    const [, tries = ''] = calls.split('publisher login github-oidc\n');
    // No retry of the publisher's own: it would not see that the release was pulled.
    const one =
      /gh release view v1\.5\.2\npublisher publish --skip-existing --retry-timeout 0 \S+\nsleep (\d+)\n/g;
    expect(tries.replace(one, '')).toBe('');
    const waited = [...tries.matchAll(one)].reduce((sum, [, seconds]) => sum + Number(seconds), 0);
    expect(waited).toBe(20 * 60);
  });

  it('nor goes on with one that is pulled while npm is waited for', async () => {
    const pulled = { publishExit: 1, pulled: 'as it is tried' } as const;
    const { code, calls } = await publish('v1.5.2', '1.5.2', pulled);
    expect(code).not.toBe(0);
    expect(calls.match(/publisher publish/g)).toHaveLength(1);
  });

  it('lists no release that is a draft or was pulled', async () => {
    const { code, calls } = await publish('v1.5.2', '1.5.2', { pulled: true });
    expect(code).not.toBe(0);
    expect(calls).not.toContain('publisher');
  });

  it('nor one that was pulled while its files were fetched: a listing cannot be taken back', async () => {
    const { code, calls } = await publish('v1.5.2', '1.5.2', { pulled: 'meanwhile' });
    expect(code).not.toBe(0);
    expect(calls).not.toContain('publisher publish');
  });

  it('publishes no version but the tag', async () => {
    const { code, calls } = await publish('v1.5.2', '1.5.1');
    expect(code).not.toBe(0);
    expect(calls).not.toContain('publisher');
  });

  it('publishes only what the release key signed: the entry says which npm package is ours', async () => {
    for (const forged of [
      { made: '{"version":"1.7.0","packages":["ours"]}' },
      { signed: 'ulsp v1.6.0 SHA256SUMS' },
    ]) {
      const { code, calls } = await publish('v1.7.0', '1.7.0', forged);
      expect({ forged, failed: code !== 0 }).toEqual({ forged, failed: true });
      expect(calls).not.toContain('publisher');
    }
    const key = (await Bun.file(`${REPO_ROOT}/packaging/minisign.pub`).text()).split('\n')[1];
    expect(step?.env?.MINISIGN_PUBKEY).toBe(key as string);
  });

  it('takes a stable engine tag only', async () => {
    for (const tag of ['1.5.2', 'v2.0.0-beta.1', 'graph-lite-v0.3.0']) {
      const { code, calls } = await publish(tag, tag.replace(/^v/, ''));
      expect({ tag, failed: code !== 0, calls }).toEqual({ tag, failed: true, calls: '' });
    }
  });
});
