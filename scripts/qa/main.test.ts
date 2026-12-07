import { describe, expect, it } from 'bun:test';

import { COMMANDS } from './main.ts';

describe('bin/qa catalog', () => {
  it('every listed command is dispatched, and every dispatched command is listed', async () => {
    const src = await Bun.file(`${import.meta.dir}/main.ts`).text();
    const dispatched = [...src.matchAll(/^ {4}case '([a-z-]+)':$/gm)].map((m) => m[1]);
    const listed = COMMANDS.map(([cmd]) => cmd.split(' ')[0]);
    expect(dispatched.sort()).toEqual([...listed].sort());
  });

  it('feeds scripts/help.ts, so the catalog cannot drift from the dispatcher', async () => {
    const help = await Bun.file(`${import.meta.dir}/../help.ts`).text();
    expect(help).toContain("from './qa/main.ts'");
  });
});
