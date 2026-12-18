import { describe, expect, it } from 'bun:test';
import { chmodSync } from 'node:fs';

import { CCACHE_MAXSIZE, ccacheEnv } from './ccache-size.ts';
import { scratchDir } from './scratch.ts';

/** The environment of a machine whose ccache answers `--show-config` with `config`. */
async function withCcache(config: string, use: (env: Record<string, string>) => Promise<void>) {
  using scratch = scratchDir('ulsp-ccache-size-');
  const tool = `${scratch.dir}/ccache`;
  await Bun.write(
    tool,
    `#!/bin/sh\n[ "$1" = --show-config ] || exit 2\ncat <<'END'\n${config}\nEND\n`,
  );
  chmodSync(tool, 0o755);
  await use({ PATH: `${scratch.dir}:/usr/bin:/bin` });
}

describe('the ccache size', () => {
  it('is raised from the default nobody chose', () =>
    withCcache('(default) log_file = \n(default) max_size = 5.0 GiB', async (env) => {
      expect(await ccacheEnv(env)).toEqual({ CCACHE_MAXSIZE });
    }));

  it.each(['(/home/u/.config/ccache/ccache.conf)', '(environment)'])(
    'stays where %s set it',
    (by) =>
      withCcache(`${by} max_size = 2.0 GiB`, async (env) => {
        expect(await ccacheEnv(env)).toEqual({});
      }),
  );

  it("is nobody's business without ccache", async () => {
    expect(await ccacheEnv({ PATH: '/nonexistent' })).toEqual({});
  });
});
