import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { run } from './plugin-query-notices.ts';

const FROM =
  '; From a/tree-sitter-x (MIT, grammar-x in third_party/manifest.json): queries/h.scm.\n';
const HELD = '; Copyright (c) 2020 A Person\n';
const SPDX = '; SPDX-License-Identifier: MIT\n';

async function check(highlights: string, spdx = 'MIT'): Promise<string[]> {
  const fx = await fixture({
    'third_party/manifest.json': JSON.stringify({ dependencies: [{ name: 'grammar-x', spdx }] }),
    'plugins/x/queries/highlights.scm': highlights,
  });
  try {
    return (await run(fx.root)).map((f) => f.message);
  } finally {
    fx.dispose();
  }
}

describe('plugin-query-notices', () => {
  it('passes a copy with its notice, and a file written here', async () => {
    expect(await check(`${FROM}${HELD}${SPDX}\n(x) @y\n`)).toEqual([]);
    expect(await check('; Authored here: upstream ships none.\n(x) @y\n')).toEqual([]);
  });

  it('reads a header with CRLF line endings', async () => {
    const crlf = (s: string) => s.replaceAll('\n', '\r\n');
    expect(await check(crlf(`${FROM}${HELD}${SPDX}\n(x) @y\n`))).toEqual([]);
    expect((await check(crlf(`${FROM}${HELD}\n`)))[0]).toContain('SPDX-License-Identifier');
  });

  it('passes a CC0 copy with no copyright holder', async () => {
    const cc0 = (s: string) => s.replace('MIT', 'CC0-1.0');
    expect(await check(`${cc0(FROM)}${cc0(SPDX)}\n(x) @y\n`, 'CC0-1.0')).toEqual([]);
  });

  it('flags a file that says nothing of its origin', async () => {
    expect((await check('(x) @y\n'))[0]).toContain('copied from');
  });

  it('flags a missing copyright and a missing license line', async () => {
    expect((await check(`${FROM}${SPDX}\n`))[0]).toContain('Copyright');
    expect((await check(`${FROM}${HELD}\n`))[0]).toContain('SPDX-License-Identifier');
  });

  it('does not take a notice below the header for one in it', async () => {
    expect(await check(`${FROM}\n(x) @y\n${HELD}${SPDX}`)).toHaveLength(2);
  });

  it('flags a license the manifest row does not have', async () => {
    expect((await check(`${FROM}${HELD}${SPDX}\n`, 'Apache-2.0'))[0]).toContain('is Apache-2.0');
  });

  it('flags an unknown row', async () => {
    const findings = await check(`${FROM.replace('grammar-x', 'grammar-z')}${HELD}${SPDX}\n`);
    expect(findings[0]).toContain('grammar-z');
  });

  it('passes on this repository', async () => {
    expect(await run(REPO_ROOT)).toEqual([]);
  });
});
