import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { type Fixture, fixture } from './lib/fixture.ts';
import { REPO_ROOT } from './lib/git.ts';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

/**
 * The dependency fetch's own guarantees (cmake/DepIntegrity.cmake, `bin/dev deps`),
 * proven without the network: the helpers run under `cmake -P` against file://
 * URLs, and `bin/dev` runs against a stub cmake that records its arguments.
 */
const INTEGRITY = `include("${REPO_ROOT}/cmake/DepIntegrity.cmake")\n`;

const sha256 = (text: string): string => new Bun.CryptoHasher('sha256').update(text).digest('hex');

interface Exit {
  code: number;
  stderr: string;
}

/** `cmake -D... -P <script>`; resolves when it exits. */
async function cmakeScript(script: string, vars: Record<string, string>): Promise<Exit> {
  const defines = Object.entries(vars).map(([k, v]) => `-D${k}=${v}`);
  const proc = Bun.spawn(['cmake', ...defines, '-P', script], { stdout: 'pipe', stderr: 'pipe' });
  const [code, stderr] = await Promise.all([proc.exited, new Response(proc.stderr).text()]);
  // CMake re-wraps a message at any space: compare on single-spaced text.
  return { code, stderr: stderr.replace(/\s+/g, ' ').trim() };
}

async function until(path: string): Promise<void> {
  while (!existsSync(path)) await Bun.sleep(5);
}

describe('ulsp_download_pinned', () => {
  const DOWNLOAD = `${INTEGRITY}ulsp_download_pinned("\${URL}" "\${SHA}" "\${DEST}")\n`;

  it('lets concurrent configures on a cold cache all succeed with one intact file', async () => {
    const body = 'pinned\n'.repeat(400_000);
    const fx = await fixture({ 'upstream/CPM.cmake': body, 'download.cmake': DOWNLOAD });
    try {
      const dest = join(fx.root, 'cache/cpm/CPM.cmake');
      const vars = { URL: `file://${fx.root}/upstream/CPM.cmake`, SHA: sha256(body), DEST: dest };
      const exits = await Promise.all(
        Array.from({ length: 6 }, () => cmakeScript(join(fx.root, 'download.cmake'), vars)),
      );

      expect(exits.filter((e) => e.code !== 0)).toEqual([]);
      expect(sha256(readFileSync(dest, 'utf8'))).toBe(vars.SHA);
      expect(readdirSync(join(fx.root, 'cache/cpm')).sort()).toEqual(['CPM.cmake', 'cmake.lock']);
    } finally {
      fx.dispose();
    }
  });

  it('waits for the configure holding the lock, then uses what it published', async () => {
    // The holder stands in for a configure mid-download. The second configure saw
    // no file; its URL does not exist, so it passes only by waiting for the lock
    // and finding the published file instead of downloading over the holder.
    const fx = await fixture({
      'holder.cmake': `file(MAKE_DIRECTORY "\${DIR}")
file(LOCK "\${DIR}" DIRECTORY)
file(WRITE "\${SIGNALS}/locked" "")
while(NOT EXISTS "\${SIGNALS}/release")
  execute_process(COMMAND "\${CMAKE_COMMAND}" -E sleep 0.01)
endwhile()
`,
      'second.cmake': `${INTEGRITY}if(EXISTS "\${DEST}")
  message(FATAL_ERROR "test setup: \${DEST} was published before the second configure started")
endif()
file(WRITE "\${SIGNALS}/second-started" "")
ulsp_download_pinned("\${URL}" "\${SHA}" "\${DEST}")
`,
      'signals/.keep': '',
    });
    try {
      const dir = join(fx.root, 'cache/cpm');
      const signals = join(fx.root, 'signals');
      const dest = join(dir, 'CPM.cmake');
      const holder = cmakeScript(join(fx.root, 'holder.cmake'), { DIR: dir, SIGNALS: signals });
      await until(join(signals, 'locked'));

      const second = cmakeScript(join(fx.root, 'second.cmake'), {
        URL: `file://${fx.root}/no-such-upstream`,
        SHA: sha256('published'),
        DEST: dest,
        SIGNALS: signals,
      });
      await until(join(signals, 'second-started'));
      await Bun.write(dest, 'published');
      await Bun.write(join(signals, 'release'), '');

      expect(await holder).toEqual({ code: 0, stderr: '' });
      expect(await second).toEqual({ code: 0, stderr: '' });
    } finally {
      fx.dispose();
    }
  });

  it('refuses content that does not match the pin, and publishes nothing', async () => {
    const fx = await fixture({ 'upstream/CPM.cmake': 're-uploaded', 'download.cmake': DOWNLOAD });
    try {
      const exit = await cmakeScript(join(fx.root, 'download.cmake'), {
        URL: `file://${fx.root}/upstream/CPM.cmake`,
        SHA: sha256('pinned'),
        DEST: join(fx.root, 'cache/cpm/CPM.cmake'),
      });

      expect(exit.code).not.toBe(0);
      expect(exit.stderr).toContain(
        `sha256 ${sha256('re-uploaded')}, expected ${sha256('pinned')}`,
      );
      expect(readdirSync(join(fx.root, 'cache/cpm'))).toEqual(['cmake.lock']);
    } finally {
      fx.dispose();
    }
  });

  it('fails naming the URL and leaves nothing behind when the download fails', async () => {
    const fx = await fixture({ 'download.cmake': DOWNLOAD });
    try {
      const dest = join(fx.root, 'cache/cpm/CPM.cmake');
      const url = `file://${fx.root}/no-such-upstream`;
      const exit = await cmakeScript(join(fx.root, 'download.cmake'), {
        URL: url,
        SHA: sha256('x'),
        DEST: dest,
      });

      expect(exit.code).not.toBe(0);
      expect(exit.stderr).toContain(`Downloading ${url} failed`);
      expect(readdirSync(join(fx.root, 'cache/cpm'))).toEqual(['cmake.lock']);
    } finally {
      fx.dispose();
    }
  });
});

describe('ulsp_require_license', () => {
  const REQUIRE = `${INTEGRITY}ulsp_require_license(yyjson "\${DIR}" LICENSE)\n`;

  async function check(files: Record<string, string>): Promise<Exit> {
    const fx = await fixture({ 'require.cmake': REQUIRE, 'src/yyjson.c': '', ...files });
    try {
      return await cmakeScript(join(fx.root, 'require.cmake'), { DIR: join(fx.root, 'src') });
    } finally {
      fx.dispose();
    }
  }

  it('accepts sources that carry their license text', async () => {
    expect(await check({ 'src/LICENSE': 'MIT License\n' })).toEqual({ code: 0, stderr: '' });
  });

  it('rejects sources with no license file', async () => {
    const exit = await check({});
    expect(exit.code).not.toBe(0);
    expect(exit.stderr).toMatch(/Dependency 'yyjson': .*\/src\/LICENSE missing/);
  });

  it('rejects a zero-byte license file — it ships no license text', async () => {
    const exit = await check({ 'src/LICENSE': '' });
    expect(exit.code).not.toBe(0);
    expect(exit.stderr).toMatch(/Dependency 'yyjson': .*\/src\/LICENSE is empty/);
    expect(exit.stderr).toContain('-DCPM_yyjson_SOURCE');
  });
});

describe('ulsp_extract_license', () => {
  // The shape of lua.h: the notice is a comment block inside a source file.
  const HEADER = `/* lua.h */
#define LUA_VERSION "5.4"

/******************************************************************************
* Copyright (C) 1994-2025 Lua.org, PUC-Rio.
*
* Permission is hereby granted, free of charge,
* ...
* THE SOFTWARE.
******************************************************************************/
`;
  const EXTRACT = `${INTEGRITY}ulsp_extract_license(lua "\${FILE}" "\${FROM}" "\${TO}" "\${OUT}")\n`;

  async function extract(from: string, to: string): Promise<{ exit: Exit; text: string | null }> {
    const fx = await fixture({ 'src/lua.h': HEADER, 'extract.cmake': EXTRACT });
    try {
      const out = join(fx.root, 'licenses/lua.txt');
      const exit = await cmakeScript(join(fx.root, 'extract.cmake'), {
        FILE: join(fx.root, 'src/lua.h'),
        FROM: from,
        TO: to,
        OUT: out,
      });
      return { exit, text: existsSync(out) ? readFileSync(out, 'utf8') : null };
    } finally {
      fx.dispose();
    }
  }

  it('cuts the notice out from the first marker through the second, undecorated', async () => {
    const { exit, text } = await extract('* Copyright (C) 1994', 'SOFTWARE.');
    expect(exit).toEqual({ code: 0, stderr: '' });
    expect(text).toBe(
      'Copyright (C) 1994-2025 Lua.org, PUC-Rio.\n\nPermission is hereby granted, free of charge,\n...\nTHE SOFTWARE.\n',
    );
  });

  it('fails naming the dependency and the marker when the pin moved the notice', async () => {
    const { exit, text } = await extract('* Copyright (C) 2099', 'SOFTWARE.');
    expect(exit.code).not.toBe(0);
    expect(exit.stderr).toContain("Dependency 'lua': license start marker '* Copyright (C) 2099'");
    expect(text).toBeNull();
  });
});

describe('bin/dev deps', () => {
  /** Runs `bin/dev deps <args>` with a stub cmake first on PATH; returns each cmake argv. */
  async function cmakeCalls(args: string[]): Promise<{ code: number; calls: string[][] }> {
    const fx: Fixture = await fixture({
      'bin/cmake': `#!/usr/bin/env bash
printf '%s\\n' "$*" >> "$(dirname "$0")/../calls"
if [ "$1" = -N ]; then echo 'CPM_SOURCE_CACHE:PATH=/stub/cache'; fi
`,
    });
    try {
      chmodSync(join(fx.root, 'bin/cmake'), 0o755);
      const proc = Bun.spawn([`${REPO_ROOT}/bin/dev`, 'deps', ...args], {
        env: { ...process.env, PATH: `${fx.root}/bin:${process.env.PATH}` },
        stdout: 'pipe',
        stderr: 'pipe',
      });
      const code = await proc.exited;
      const log = join(fx.root, 'calls');
      const calls = existsSync(log)
        ? readFileSync(log, 'utf8')
            .trim()
            .split('\n')
            .map((line) => line.split(' '))
        : [];
      return { code, calls };
    } finally {
      fx.dispose();
    }
  }

  // A build tree remembers ULSP_DEPS_OFFLINE from its last configure and a system
  // GoogleTest hides the pinned one: both modes configure a fresh throwaway tree,
  // say which mode they mean, and fetch GoogleTest like every other pin.
  for (const [args, offline] of [
    [[], 'OFF'],
    [['--offline-check'], 'ON'],
  ] as const) {
    it(`deps ${args.join(' ')} configures a fresh tree with ULSP_DEPS_OFFLINE=${offline}`, async () => {
      const { code, calls } = await cmakeCalls([...args]);
      expect(code).toBe(0);
      expect(calls[0]).toEqual([
        '--preset',
        'dev',
        '--fresh',
        '-B',
        'build/deps',
        `-DULSP_DEPS_OFFLINE=${offline}`,
        '-DCMAKE_DISABLE_FIND_PACKAGE_GTest=ON',
      ]);
    });
  }

  it('rejects an unknown mode before configuring anything', async () => {
    expect(await cmakeCalls(['--nope'])).toEqual({ code: 2, calls: [] });
  });
});
