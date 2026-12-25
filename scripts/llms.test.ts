import { describe, expect, it } from 'bun:test';
import { statSync } from 'node:fs';

import { REPO_ROOT } from './lib/git.ts';

/**
 * llms.txt is read by an AI that somebody pointed at this repository, often with nothing but a web
 * fetch: it acts on what it finds there, and cannot tell a dead link or tool from a live one. The
 * entry it gives is held by shared-entry.test.ts, its commands by engine_cli_doc_commands_test.
 */
const RAW = 'https://raw.githubusercontent.com/developerz-ai/universal-lsp/main/';
const text = await Bun.file(`${REPO_ROOT}/llms.txt`).text();
const contract = (name: string) =>
  Bun.file(`${REPO_ROOT}/tests/engine/contract/golden/${name}.json`).json();

/** What stands between the heading `title` and the next one. */
function section(title: string): string {
  const [, after] = text.split(`\n## ${title}\n`);
  if (after === undefined) throw new Error(`llms.txt has no section "${title}"`);
  return after.split('\n## ')[0] as string;
}

describe('llms.txt', () => {
  it('has the form of one, and is short enough to be read whole', () => {
    expect(text).toMatch(/^# ulsp\n\n> [^\n]+\n\n/);
    expect(text.length).toBeLessThan(6 * 1024);
  });

  it('is what the first screen of the README points at', async () => {
    const readme = await Bun.file(`${REPO_ROOT}/README.md`).text();
    expect(readme.split('\n## ')[0]).toContain(`[llms.txt](${RAW}llms.txt)`);
  });

  it('links to files that are here, each as the text itself', () => {
    const links = [...text.matchAll(/\]\(([^)\s]+)\)/g)].map((m) => m[1] as string);
    expect(links.length).toBeGreaterThan(8);
    const dead = links.filter(
      (link) =>
        !link.startsWith(RAW) ||
        !statSync(`${REPO_ROOT}/${link.slice(RAW.length)}`, { throwIfNoEntry: false })?.isFile(),
    );
    expect(dead).toEqual([]);
  });

  it('names every tool the server has, and no other', async () => {
    const { tools } = (await contract('mcp_tools')) as { tools: { name: string }[] };
    // Up to the colon on a line of its own tool; all of them on the last line.
    const lines = section('Which tool for which question').split('\n');
    const named = lines
      .filter((line) => line.startsWith('- '))
      .flatMap((line) => (line.startsWith('- Also ') ? line : (line.split(':')[0] as string)))
      .flatMap((line) => [...line.matchAll(/`([a-z_]+)`/g)].map((m) => m[1] as string));
    expect(named.sort()).toEqual(tools.map((tool) => tool.name).sort());
  });

  it('names every client that `ulsp install` can set up', async () => {
    const { commands } = (await contract('cli')) as {
      commands: { name: string; flags: { name: string; choices?: string[] }[] }[];
    };
    const flags = commands.find((command) => command.name === 'install')?.flags;
    const clients = flags?.find((flag) => flag.name === '--client')?.choices ?? [];
    expect(clients).toContain('claude');
    const step = section("Set it up in the user's project").match(/^2\. .*$/m)?.[0] ?? '';
    const missing = clients.filter(
      (client) => client !== 'claude' && !step.includes(`\`${client}\``),
    );
    expect(missing).toEqual([]);
  });

  it("gives a paragraph for the project's instructions that stays short", () => {
    const paragraph = text.match(/```markdown\n([\s\S]*?)```/)?.[1] ?? '';
    const lines = paragraph.split('\n').filter((line) => line !== '' && !line.startsWith('#'));
    expect(lines.length).toBeGreaterThan(0);
    expect(lines.length).toBeLessThanOrEqual(4);
  });
});
