import { expect, it } from 'bun:test';
import { chmodSync, cpSync } from 'node:fs';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { objectsOf } from './compile-objects.ts';

it('names each object once, relative to the tree, whatever way CMake wrote it', () => {
  const entry = { directory: '/t', file: '/s/x.c' };
  const commands = [
    { ...entry, output: 'a.dir/x.o' },
    { ...entry, output: '/t/b.dir/y.o' },
    { ...entry, output: 'a.dir/x.o' },
    { ...entry, command: 'cc -o c.dir/z.o -c /s/x.c' },
    { ...entry, command: 'cc -E /s/x.c' },
  ];
  expect(objectsOf(commands)).toEqual(['a.dir/x.o', 'b.dir/y.o', 'c.dir/z.o']);
});

it('are targets ninja builds without the program they are for', async () => {
  using scratch = scratchDir('ulsp-objects-');
  const { dir } = scratch;
  await Bun.write(
    `${dir}/CMakeLists.txt`,
    'cmake_minimum_required(VERSION 3.24)\nproject(p C)\nset(CMAKE_EXPORT_COMPILE_COMMANDS ON)\nadd_executable(app main.c)\n',
  );
  await Bun.write(`${dir}/main.c`, 'int main(void) { return 0; }\n');
  const must = async (argv: string[]) => expect((await run(argv)).code).toBe(0);
  await must(['cmake', '-G', 'Ninja', '-S', dir, '-B', `${dir}/b`]);
  const objects = objectsOf(await Bun.file(`${dir}/b/compile_commands.json`).json());
  expect(objects).toHaveLength(1);
  await must(['cmake', '--build', `${dir}/b`, '--target', ...objects]);
  expect(await Bun.file(`${dir}/b/${objects[0]}`).exists()).toBe(true);
  expect(await Bun.file(`${dir}/b/app`).exists()).toBe(false);
});

it('does nothing for a shard that has no object: a bare --target builds every program', async () => {
  using scratch = scratchDir('ulsp-objects-');
  const { dir } = scratch;
  for (const path of ['scripts/ci/compile-objects.ts', 'scripts/lib'])
    cpSync(`${REPO_ROOT}/${path}`, `${dir}/${path}`, { recursive: true });
  const database = [{ directory: `${dir}/build/dev`, file: '/s/x.c', output: 'a.dir/x.o' }];
  await Bun.write(`${dir}/build/dev/compile_commands.json`, JSON.stringify(database));
  await Bun.write(`${dir}/bin/cmake`, `#!/bin/sh\necho "$@" >> ${dir}/asked\n`);
  chmodSync(`${dir}/bin/cmake`, 0o755);
  const env = { ...process.env, PATH: `${dir}/bin:${process.env.PATH}` };
  for (const [shard, said] of [
    ['2/2', '0 of 1 objects'],
    ['1/2', '1 of 1 objects'],
  ] as const) {
    const argv = [process.execPath, 'run', `${dir}/scripts/ci/compile-objects.ts`, 'dev', shard];
    const done = await run(argv, dir, env);
    expect({ shard, code: done.code, said: done.stdout.trim() }).toEqual({ shard, code: 0, said });
  }
  // Only the shard that has one.
  expect(await Bun.file(`${dir}/asked`).text()).toBe('--build --preset dev --target a.dir/x.o\n');
});
