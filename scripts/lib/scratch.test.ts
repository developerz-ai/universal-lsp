import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, existsSync, mkdirSync, readdirSync } from 'node:fs';
import { Glob } from 'bun';

import { run } from './cmd.ts';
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

  it('is gone when a test run ends, passed or failed, in one process or in several', async () => {
    // `bun test` ends without the `exit` event: bunfig.toml's preload stands in for it.
    using scratch = scratchDir('ulsp-scratch-test-');
    const file = (name: string, then: string) =>
      Bun.write(
        `${scratch.dir}/${name}.test.ts`,
        `import { it } from 'bun:test';
         import { scratchDir } from ${module('./scratch.ts')};
         scratchDir('of-the-file-');
         it('leaves one', () => { scratchDir('of-the-test-'); ${then} });`,
      );
    await file('passes', '');
    await file('fails', "throw new Error('x');");
    for (const mode of [[], ['--parallel=2']]) {
      const temp = mkdirSync(`${scratch.dir}/temp${mode.length}`, { recursive: true }) as string;
      const files = [`${scratch.dir}/passes.test.ts`, `${scratch.dir}/fails.test.ts`];
      const ran = await run(['bun', 'test', ...files, ...mode], REPO_ROOT, {
        ...process.env,
        TMPDIR: temp,
      });
      expect(ran.stderr).toContain('1 pass');
      expect(ran.stderr).toContain('1 fail');
      expect({ mode, left: readdirSync(temp) }).toEqual({ mode, left: [] });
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

it('no script starts a process that a signal would leave behind', async () => {
  const found: string[] = [];
  for (const file of new Glob('scripts/**/*.ts').scanSync({ cwd: REPO_ROOT })) {
    if (file.endsWith('.test.ts')) continue;
    const text = await Bun.file(`${REPO_ROOT}/${file}`).text();
    if (/\bBun\.spawn\(/.test(text) && !/\btrack\(/.test(text)) found.push(file);
  }
  expect(found).toEqual([]);
});
