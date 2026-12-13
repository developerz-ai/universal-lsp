import { describe, expect, it } from 'bun:test';

import { COMMANDS } from './main.ts';

describe('bin/qa catalog', () => {
  it('names each command once, and points each at a module that exports it', async () => {
    const names = COMMANDS.map(({ usage }) => usage.split(' ')[1]);
    expect(new Set(names).size).toBe(names.length);
    const src = await Bun.file(`${import.meta.dir}/main.ts`).text();
    const targets = [...src.matchAll(/await import\('(\S+)'\)\)\.(\w+)\(args\)/g)];
    expect(targets).toHaveLength(names.length);
    for (const [, path = '', main = ''] of targets)
      expect(typeof (await import(path))[main]).toBe('function');
  });

  it('feeds scripts/help.ts, so the catalog cannot drift from the dispatcher', async () => {
    const help = await Bun.file(`${import.meta.dir}/../help.ts`).text();
    expect(help).toContain("from './qa/main.ts'");
  });
});
