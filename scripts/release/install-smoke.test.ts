import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdirSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import {
  installFrom,
  installOnPath,
  PACKAGES,
  PUBLISHED,
  parseUserPath,
  RATE_LIMITED,
  updateItself,
} from './install-smoke.ts';

/** install-smoke.ts with a shell script for `ulsp`. The real one is release-build.yml's. */
setDefaultTimeout(60_000);

/** `ulsp` in sh, at `version`; its `update` does what `update` says. */
async function fake(path: string, version: string, update = 'exit 1') {
  await Bun.write(
    path,
    `#!/bin/sh\ncase "$1" in update) ${update} ;; *) echo ${version} ;; esac\n`,
  );
  chmodSync(path, 0o755);
}

/** Installs from a release directory whose tarball holds `ulsp` at `version`, when it is told 1.2.3. */
async function installing(version: string) {
  using scratch = scratchDir('ulsp-install-smoke-test-');
  const target = `ulsp-${process.platform}-${process.arch}`;
  const dist = join(scratch.dir, 'dist');
  mkdirSync(dist);
  await fake(join(scratch.dir, target, 'bin/ulsp'), version);
  const tar = await run(['tar', '-czf', join(dist, `${target}.tar.gz`), target], scratch.dir);
  expect(tar.code).toBe(0);
  return await installFrom(dist, join(scratch.dir, 'prefix'), '1.2.3');
}

/** What becomes of an installed `ulsp` whose `update` runs this line of sh. */
async function updating(update: string) {
  using scratch = scratchDir('ulsp-install-smoke-test-');
  const binary = join(scratch.dir, 'ulsp');
  await fake(join(scratch.dir, 'next'), PUBLISHED);
  await fake(binary, '1.2.3', update.replaceAll('$DIR', scratch.dir));
  return await updateItself(binary, join(scratch.dir, 'state'));
}

describe('install-smoke.ts', () => {
  it('installs from a directory of release files with the install script', async () => {
    expect(await installing('1.2.3')).toEndWith('/prefix/bin/ulsp');
  });

  it('refuses a tarball of another version', async () => {
    await expect(installing('1.2.2')).rejects.toThrow('printed "1.2.2\\n", not 1.2.3');
  });

  it('wants the binary to have replaced itself, not only to have said so', async () => {
    expect(await updating('mv "$DIR/next" "$0"')).toContain(PUBLISHED);
    await expect(updating('exit 0')).rejects.toThrow(`not ${PUBLISHED}`);
    await expect(updating('echo "no such host" >&2; exit 1')).rejects.toThrow('no such host');
  });

  it('forgives the one refusal that is about the runner, in the words ulsp uses', async () => {
    expect(await updating(`echo "${RATE_LIMITED}" >&2; exit 1`)).toStartWith('not tried');
    const source = await Bun.file(`${REPO_ROOT}/engine/src/update/self_update.cpp`).text();
    expect(source).toContain(RATE_LIMITED);
  });

  it('reads the PATH of a user as `reg query` prints it', () => {
    const printed = (line: string) => `\r\nHKEY_CURRENT_USER\\Environment\r\n${line}\r\n\r\n`;
    expect(parseUserPath(printed('    Path    REG_EXPAND_SZ    %USERPROFILE%\\a b;C:\\c'))).toEqual(
      {
        kind: 'REG_EXPAND_SZ',
        value: '%USERPROFILE%\\a b;C:\\c',
      },
    );
    expect(parseUserPath(printed('    Path    REG_SZ    '))).toEqual({ kind: 'REG_SZ', value: '' });
    const others =
      '    TEMP    REG_EXPAND_SZ    %USERPROFILE%\\Temp\r\n    PathX    REG_SZ    C:\\x';
    expect(parseUserPath(printed(others))).toBeUndefined();
    expect(parseUserPath(printed(`${others}\r\n    PATH    REG_SZ    C:\\a`))?.value).toBe('C:\\a');
  });

  /** installOnPath() of nothing, which fails, on a `reg` that is these lines of sh: what it was asked. */
  async function onPath(reg: string, why: string) {
    using scratch = scratchDir('ulsp-install-smoke-test-');
    const calls = join(scratch.dir, 'calls');
    await Bun.write(
      join(scratch.dir, 'reg'),
      `#!/bin/sh\nhere='${scratch.dir}'\necho "$1\${4:+ $4}" >> '${calls}'\n${reg}\n`,
    );
    chmodSync(join(scratch.dir, 'reg'), 0o755);
    const path = process.env.PATH;
    process.env.PATH = `${scratch.dir}:${path}`;
    try {
      const done = installOnPath(scratch.dir, join(scratch.dir, 'prefix'), '1.2.3');
      await expect(done).rejects.toThrow(why);
    } finally {
      process.env.PATH = path;
    }
    return (await Bun.file(calls).text()).trim().split('\n');
  }

  it('writes no PATH when it cannot read or keep the one there is: it has to put that back', async () => {
    const denied = "{ echo 'Access is denied.' >&2; exit 1; }";
    expect(await onPath(denied, 'Access is denied.')).toEqual(['query']);
    const unkept = `[ "$1" != export ] || ${denied}`;
    expect(await onPath(unkept, 'Access is denied.')).toEqual(['query', 'export /y']);
  });

  it('puts the PATH back as the registry had it, and not as `reg query` prints it', async () => {
    // `import` takes nothing but what `export` wrote.
    const registry = (printed: string) => `case "$1" in
  query) printf '%s\\r\\n' '${printed}' ;;
  export) echo 'as it is' > "$3" ;;
  import) [ "$(cat "$2")" = 'as it is' ] || echo other >> "$here/calls" ;;
esac`;
    const calls = (printed: string) => onPath(registry(printed), 'exited');
    const tried = ['query', 'export /y', 'add ULSP_SMOKE_PREFIX', 'add Path'];
    expect(await calls('    Path    REG_SZ     C:\\a')).toEqual([
      ...tried,
      'import',
      'delete ULSP_SMOKE_PREFIX',
    ]);
    expect(await calls('    TEMP    REG_SZ    C:\\t')).toEqual([
      ...tried,
      'delete Path',
      'delete ULSP_SMOKE_PREFIX',
    ]);
  });

  it('installs packages in images pinned by digest', () => {
    for (const { image } of PACKAGES) expect(image).toMatch(/^[a-z]+:[\w.-]+@sha256:[0-9a-f]{64}$/);
  });
});
