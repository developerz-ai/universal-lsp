import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, existsSync, readdirSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from './git.ts';
import { scratchDir } from './scratch.ts';

// A hang guard, not a speed check (scripts/deps.test.ts).
setDefaultTimeout(60_000);

const module = (name: string) => JSON.stringify(new URL(name, import.meta.url).href);

/** A script that opens a scratch directory, prints it, and then does `then`. */
async function script(then: string) {
  const proc = Bun.spawn(
    [
      process.execPath,
      '-e',
      `import { scratchDir } from ${module('./scratch.ts')};
       import { runOrThrow } from ${module('./cmd.ts')};
       using scratch = scratchDir('ulsp-scratch-test-');
       console.log(scratch.dir);
       ${then}`,
    ],
    { stdout: 'pipe', stderr: 'ignore' },
  );
  const { value } = await proc.stdout.getReader().read();
  return { proc, dir: new TextDecoder().decode(value).trim() };
}

describe('scratchDir', () => {
  it('lives as long as its scope', () => {
    let dir: string;
    {
      using scratch = scratchDir('ulsp-scratch-test-');
      dir = scratch.dir;
      expect(existsSync(dir)).toBe(true);
    }
    expect(existsSync(dir)).toBe(false);
  });

  it('is removed when the script fails, exits, or dies of a thrown error', async () => {
    for (const [then, code] of [
      ["await runOrThrow(['false']);", 1],
      ['process.exit(3);', 3],
      ["throw new Error('x');", 1],
    ] as const) {
      const { proc, dir } = await script(then);
      expect(dir).toContain('ulsp-scratch-test-');
      expect({ then, code: await proc.exited, left: existsSync(dir) }).toEqual({
        then,
        code,
        left: false,
      });
    }
  });

  it.skipIf(process.platform === 'win32')(
    'loses no work when it cannot be removed: tries again on the way out, and says so then',
    async () => {
      // A directory nobody may write in keeps what is in it, as Windows does what is open.
      const work = (then: string) => `
        const { chmodSync, mkdirSync, writeFileSync } = require('node:fs');
        {
          using inner = scratchDir('inner-', scratch.dir);
          mkdirSync(inner.dir + '/shut');
          writeFileSync(inner.dir + '/shut/file', '');
          chmodSync(inner.dir + '/shut', 0o555);
          globalThis.shut = inner.dir + '/shut';
        }
        console.error('went on');
        ${then}`;
      const ran = async (then: string) => {
        using scratch = scratchDir('ulsp-scratch-test-');
        const proc = Bun.spawn(
          [
            process.execPath,
            '-e',
            `import { scratchDir } from ${module('./scratch.ts')};
             const scratch = { dir: ${JSON.stringify(scratch.dir)} };
             ${work(then)}`,
          ],
          { stdout: 'ignore', stderr: 'pipe' },
        );
        const stderr = await new Response(proc.stderr).text();
        const left = readdirSync(scratch.dir);
        for (const dir of left) chmodSync(`${scratch.dir}/${dir}/shut`, 0o755);
        return { code: await proc.exited, stderr, left: left.length };
      };
      expect(await ran('chmodSync(globalThis.shut, 0o755);')).toEqual({
        code: 0,
        stderr: 'went on\n',
        left: 0,
      });
      const stuck = await ran('');
      expect(stuck).toMatchObject({ code: 0, left: 1 });
      expect(stuck.stderr).toContain('is left behind: ');
    },
  );

  it.skipIf(process.platform === 'win32')(
    'is removed on SIGINT and SIGTERM, with a command running or without',
    async () => {
      for (const then of ["await runOrThrow(['sleep', '300']);", 'await Bun.sleep(300_000);'])
        for (const [name, code] of [
          ['SIGINT', 130],
          ['SIGTERM', 143],
        ] as const) {
          const { proc, dir } = await script(then);
          expect(existsSync(dir)).toBe(true);
          await Bun.sleep(200);
          proc.kill(name);
          expect({ name, code: await proc.exited, left: existsSync(dir) }).toEqual({
            name,
            code,
            left: false,
          });
        }
    },
  );
});

it('no script makes a temp directory, or starts a process, that a signal would leave behind', async () => {
  // corpus.ts publishes a generation it must keep, and removes it itself on failure.
  const DIRS = new Set([
    'scripts/lib/scratch.ts',
    'scripts/lib/fixture.ts',
    'scripts/qa/corpus.ts',
  ]);
  // The report's staging directory: written and renamed with no await in between.
  DIRS.add('scripts/qa/lib/paths.ts');
  const found: string[] = [];
  for (const file of new Glob('scripts/**/*.ts').scanSync({ cwd: REPO_ROOT })) {
    if (file.endsWith('.test.ts')) continue;
    const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
    if (/\bmkdtemp(?:Sync)?\(/.test(text) && !DIRS.has(file)) found.push(`${file}: mkdtemp`);
    if (/\bBun\.spawn\(/.test(text) && !/\btrack\(/.test(text)) found.push(`${file}: Bun.spawn`);
  }
  expect(found).toEqual([]);
});
