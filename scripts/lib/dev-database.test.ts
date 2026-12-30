import { afterEach, beforeEach, describe, expect, it } from 'bun:test';
import { rmSync, utimesSync } from 'node:fs';

import { DEV_DATABASE, DevDatabaseError, devDatabase, movedPaths } from './dev-database.ts';
import { type Fixture, fixture } from './fixture.ts';

describe('the dev compile database of a checkout', () => {
  let fx: Fixture;
  let main: string;
  const worktree = (name: string) => `${main}/.claude/worktrees/${name}`;
  /** A database whose one source says which checkout wrote it, and how old it is. */
  async function built(checkout: string, age: number) {
    const file = `${checkout}/engine/src/a.cpp`;
    const command = `c++ "-DAT=\\"${checkout}/docs\\"" "-I${checkout}/build/dev/generated" -c "${file}"`;
    const entries = [{ directory: `${checkout}/build/dev`, file, command }];
    await Bun.write(`${checkout}/${DEV_DATABASE}`, JSON.stringify(entries));
    utimesSync(`${checkout}/${DEV_DATABASE}`, age, age);
  }
  beforeEach(async () => {
    fx = await fixture({ 'main checkout/.git/HEAD': '' });
    main = `${fx.root}/main checkout`;
    for (const name of ['own', 'old', 'new', 'unbuilt'])
      await Bun.write(`${worktree(name)}/.git`, `gitdir: ${main}/.git/worktrees/${name}\n`);
  });
  afterEach(() => fx.dispose());

  it('is its own where it has one, however old, and else the newest of the repository', async () => {
    await built(worktree('own'), 100);
    await built(worktree('old'), 200);
    await built(worktree('new'), 400);
    await built(main, 300);
    expect((await devDatabase(worktree('own'))).from).toBe(worktree('own'));
    expect((await devDatabase(worktree('unbuilt'))).from).toBe(worktree('new'));
    rmSync(worktree('new'), { recursive: true });
    expect((await devDatabase(worktree('unbuilt'))).from).toBe(main);
  });

  it('names the sources here, and what the other build generated there', async () => {
    const [here, there] = [worktree('unbuilt'), worktree('new')];
    await built(there, 100);
    const { commands } = await devDatabase(here);
    const file = `${here}/engine/src/a.cpp`;
    const flags = [`-DAT="${here}/docs"`, `-I${there}/build/dev/generated`];
    expect(commands).toEqual([
      { directory: `${there}/build/dev`, file, arguments: ['c++', ...flags, '-c', file] },
    ]);
  });

  it('says which command makes one where there is none', async () => {
    await expect(devDatabase(main)).rejects.toThrow(DevDatabaseError);
    await expect(devDatabase(worktree('unbuilt'))).rejects.toThrow('Fix: cmake --preset dev');
  });
});

it('movedPaths moves a checkout, not one whose name goes on from it', () => {
  const moved = (text: string) => movedPaths(text, '/w/a', '/w/b');
  expect(moved('-ffile-prefix-map=/w/a=.')).toBe('-ffile-prefix-map=/w/b=.');
  expect(moved('-DROOT="/w/a"')).toBe('-DROOT="/w/b"');
  expect(moved('/w/a')).toBe('/w/b');
  expect(moved('/w/a/build/dev/x.h')).toBe('/w/a/build/dev/x.h');
  expect(moved('/w/a/builder/x.h')).toBe('/w/b/builder/x.h');
  expect(moved('/w/a-2/x.h')).toBe('/w/a-2/x.h');
});
