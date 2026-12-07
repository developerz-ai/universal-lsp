import { describe, expect, it } from 'bun:test';
import { readdirSync } from 'node:fs';

import { CATALOG } from './help.ts';
import { REPO_ROOT } from './lib/git.ts';

/**
 * A command nobody can discover is a command nobody runs. The catalog is the one
 * list, so a new bin/ script or bin/dev subcommand must land in it.
 */
const listed = CATALOG.map(([cmd]) => cmd);

describe('help catalog', () => {
  it('lists every script under bin/', () => {
    const missing = readdirSync(`${REPO_ROOT}/bin`)
      .map((name) => `bin/${name}`)
      .filter((bin) => !listed.some((cmd) => cmd === bin || cmd.startsWith(`${bin} `)));
    expect(missing).toEqual([]);
  });

  it('lists every bin/dev subcommand', async () => {
    const dev = await Bun.file(`${REPO_ROOT}/bin/dev`).text();
    // Case labels: `  build)`, `  help|-h|--help)`. The first alternative is the name.
    const subcommands = [...dev.matchAll(/^ {2}([a-z][a-z-]*)(?:\|[^)]*)?\)$/gm)].map((m) => m[1]);
    expect(subcommands.length).toBeGreaterThan(5);
    const missing = subcommands.filter(
      (sub) => !listed.some((cmd) => cmd === `bin/dev ${sub}` || cmd.startsWith(`bin/dev ${sub} `)),
    );
    expect(missing).toEqual([]);
  });

  it('lists each command once', () => {
    expect(new Set(listed).size).toBe(listed.length);
  });
});
