import { describe, expect, it } from 'bun:test';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';

/**
 * The entry a repository shares in its `.mcp.json` is written once, in
 * engine/include/engine/install/project_entry.hpp, and copied by hand into the pages that show it.
 * A copy that fell behind would be pasted into repositories for years: each is held to the code.
 */
const HEADER = 'engine/include/engine/install/project_entry.hpp';
const PACKAGE = '@developerz.ai/ulsp';

/** The text of `kSharedLaunch`, its string literals joined. */
async function launchInCode(): Promise<string> {
  const header = await Bun.file(`${REPO_ROOT}/${HEADER}`).text();
  const literals = header.match(/kSharedLaunch =\s*((?:"[^"]*"\s*)+);/)?.[1];
  if (!literals) throw new Error(`${HEADER} no longer defines kSharedLaunch as string literals`);
  return [...literals.matchAll(/"([^"]*)"/g)].map((m) => m[1]).join('');
}

/** Files that show the text now; plans and changelogs say what was, tests hold older wordings. */
async function files(): Promise<string[]> {
  const past = [
    ':!docs/plans',
    ':!*CHANGELOG*',
    ':!docs/changelog',
    ':!tests',
    ':!scripts',
    ':!engine',
  ];
  const listed = await run(
    ['git', 'grep', '-l', '-F', 'command -v ulsp', '--', '.', ...past],
    REPO_ROOT,
  );
  if (listed.code !== 0) throw new Error(`git grep exited ${listed.code}: ${listed.stderr}`);
  return listed.stdout.trim().split('\n');
}

/** The JSON of a `.json` file, or of each fence of a page that has the text. */
function documents(name: string, text: string): string[] {
  if (name.endsWith('.json')) return [text];
  return [...text.matchAll(/```json\n([\s\S]*?)```/g)]
    .map((m) => m[1] as string)
    .filter((json) => json.includes('command -v ulsp'));
}

describe('the entry a repository shares', () => {
  it('is the same text wherever it is shown', async () => {
    const launch = await launchInCode();
    expect(launch).toContain(`${PACKAGE}@latest serve --mcp`);
    const shown = await files();
    expect(shown.sort()).toEqual([
      '.mcp.json',
      'README.md',
      'docs/engine/distribution.md',
      'llms.txt',
      'packages/npm/ulsp/README.md',
      'packaging/agents/claude-code/mcp.json',
    ]);
    for (const name of shown) {
      const text = await Bun.file(`${REPO_ROOT}/${name}`).text();
      const found = documents(name, text);
      // Every mention is inside JSON that is read below, so none can differ unseen.
      const inside = found.reduce((n, json) => n + json.split('command -v ulsp').length - 1, 0);
      expect([name, inside]).toEqual([name, text.split('command -v ulsp').length - 1]);
      for (const json of found) {
        const entry = JSON.parse(json).mcpServers.ulsp;
        expect([name, entry]).toEqual([
          name,
          { type: 'stdio', command: 'sh', args: ['-c', launch] },
        ]);
        // As `ulsp install --project`, biome and prettier write it: no copy is reformatted later.
        const line = json.split('\n').find((l) => l.includes('command -v ulsp')) ?? '';
        expect([name, line.trim()]).toEqual([name, JSON.stringify(launch)]);
      }
    }
  });
});
