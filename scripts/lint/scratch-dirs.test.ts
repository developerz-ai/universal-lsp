import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { ALLOWLIST, run } from './scratch-dirs.ts';

/** Spelled apart, so the fixtures below do not trip the guard they test. */
const SYNC = 'mkdtemp' + 'Sync(';
const ASYNC = 'mkdtemp' + '(';

const where = async (files: Record<string, string>) => {
  const fx = await fixture(files);
  return (await run(fx.root)).map(({ file, line }) => `${file}:${line}`).sort();
};

describe('scratch-dirs', () => {
  it('flags every bare mkdtemp of a script, a bench or a test', async () => {
    expect(
      await where({
        'scripts/a.test.ts': `import x;\nconst dir = ${SYNC}join(tmpdir(), 'a-'));\n`,
        'scripts/lib/b.ts': `const dir = await ${ASYNC}join(tmpdir(), 'b-'));\n`,
        'bench/c.ts': `const dir = fs.${SYNC}'c-');\n`,
        'scripts/lib/d.ts': `${SYNC}\n  'd-',\n);\n${SYNC}'e-');\n`,
      }),
    ).toEqual([
      'bench/c.ts:1',
      'scripts/a.test.ts:2',
      'scripts/lib/b.ts:1',
      'scripts/lib/d.ts:1',
      'scripts/lib/d.ts:4',
    ]);
  });

  it('passes scratchDir, a word in a comment, and the bindings, which know no script here', async () => {
    expect(
      await where({
        'scripts/a.test.ts': `// ${SYNC}x) leaks\nconst dir = scratchDir('a-').dir;\n`,
        'bindings/javascript/test/b.test.ts': `const dir = ${SYNC}'b-');\n`,
      }),
    ).toEqual([]);
  });

  it('allows the listed files and no others, and each of them needs it', async () => {
    const files = Object.fromEntries(Object.keys(ALLOWLIST).map((file) => [file, `${SYNC}x);`]));
    expect(await where({ ...files, 'scripts/z.ts': `${SYNC}x);` })).toEqual(['scripts/z.ts:1']);
    for (const file of Object.keys(ALLOWLIST))
      expect(await Bun.file(`${REPO_ROOT}/${file}`).text()).toContain(SYNC);
  });
});
