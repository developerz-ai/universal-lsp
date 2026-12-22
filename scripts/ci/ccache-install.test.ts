import { describe, expect, it } from 'bun:test';
import { chmodSync, existsSync, mkdirSync, mkdtempSync, readFileSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';

const VERSION = '4.14.3';

/**
 * The script itself, with a `curl` that serves an archive of its own, whose checksum is wrong
 * unless `trusted` makes the checksum tools believe it.
 */
async function install(system: string | undefined, trusted: boolean) {
  const temp = mkdtempSync(join(tmpdir(), 'ulsp-ccache-'));
  try {
    const stub = async (name: string, body: string) => {
      await Bun.write(join(temp, 'bin', name), `#!/bin/sh\n${body}\n`);
      chmodSync(join(temp, 'bin', name), 0o755);
    };
    const release = `ccache-${VERSION}-${system === 'Windows' ? 'windows-x86_64' : 'darwin'}`;
    mkdirSync(join(temp, 'served', release), { recursive: true });
    await Bun.write(join(temp, 'served', release, 'ccache'), '#!/bin/sh\necho ccache version x\n');
    chmodSync(join(temp, 'served', release, 'ccache'), 0o755);
    await run(['tar', '-czf', 'served.tar.gz', '-C', 'served', release], temp);
    // curl ... -o <archive> <url>
    await stub(
      'curl',
      `while [ "$1" != -o ]; do shift; done\necho "$3" >> "${temp}/urls"\ncp "${temp}/served.tar.gz" "$2"`,
    );
    if (trusted) await stub('sha256sum', 'cat > /dev/null');
    // Git's bash on a Windows runner: no unzip, and a tar that reads no zip. Windows has one.
    await stub('unzip', 'exit 127');
    await stub('cygpath', 'echo "$2"');
    await stub('../windows/System32/tar.exe', '[ "$1" = -xf ] && exec tar -xzf "$2"');
    const exported = join(temp, 'github-path');
    const result = await run(
      [`${REPO_ROOT}/scripts/ci/ccache-install.sh`, join(temp, 'ccache')],
      temp,
      {
        PATH: `${temp}/bin:${process.env.PATH}`,
        ...(system === undefined ? {} : { RUNNER_OS: system }),
        ...(system === 'Windows' ? { SYSTEMROOT: join(temp, 'windows') } : {}),
        GITHUB_PATH: exported,
      },
    );
    const read = (path: string) =>
      existsSync(path) ? readFileSync(path, 'utf8').replaceAll(temp, '<temp>').trim() : '';
    return { code: result.code, path: read(exported), url: read(join(temp, 'urls')) };
  } finally {
    rmSync(temp, { recursive: true, force: true });
  }
}

describe('scripts/ci/ccache-install.sh', () => {
  const page = `https://github.com/ccache/ccache/releases/download/v${VERSION}`;

  it('puts the pinned release of the project on the path of the steps that follow', async () => {
    for (const [system, release, archive] of [
      ['macOS', `ccache-${VERSION}-darwin`, 'tar.gz'],
      ['Windows', `ccache-${VERSION}-windows-x86_64`, 'zip'],
    ] as const)
      expect(await install(system, true)).toEqual({
        code: 0,
        path: `<temp>/ccache/${release}`,
        url: `${page}/${release}.${archive}`,
      });
  });

  it('installs nothing that is not the release it pins', async () => {
    for (const [system, archive] of [
      ['macOS', `ccache-${VERSION}-darwin.tar.gz`],
      ['Windows', `ccache-${VERSION}-windows-x86_64.zip`],
    ] as const) {
      const refused = await install(system, false);
      expect(refused).toMatchObject({ path: '', url: `${page}/${archive}` });
      expect(refused.code).not.toBe(0);
    }
  });

  it('refuses a system it has no release for, before it downloads anything', async () => {
    for (const system of ['Linux', undefined])
      expect(await install(system, true)).toEqual({ code: 2, path: '', url: '' });
  });
});
