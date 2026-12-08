/**
 * `bin/qa all [repo...]` — the dev QA pass in one command: smoke on each repo
 * (default: this repo, ../developerz.ai, ripgrep), the MCP session on the first,
 * the codegraph differential on the last. Writes tmp/qa/<date>/all.md — the tables
 * a PR body pastes — and exits 1 if any smoke or MCP check failed.
 */
import { join } from 'node:path';

import { ok, warn } from '../lib/log.ts';
import { resolveTarget } from './corpus.ts';
import { diffRepo, diffTables } from './diff-codegraph.ts';
import { reportDir } from './lib/paths.ts';
import { QaError } from './lib/stats.ts';
import { mcpRepo, mcpTables } from './mcp.ts';
import { type SmokeReport, smokeRepo, smokeTables } from './smoke.ts';

const DEFAULT = ['universal-lsp', 'developerz.ai', 'ripgrep'];

export async function allMain(args: string[]): Promise<number> {
  const specs = args.length ? args : DEFAULT;
  const targets = await Promise.all(specs.map(resolveTarget));
  const out = reportDir(new Date());
  const smoke: SmokeReport[] = [];
  for (const t of targets) smoke.push(await smokeRepo(t));
  const first = targets[0];
  const last = targets.at(-1);
  if (!first || !last) throw new QaError('bin/qa all needs at least one repo');
  const mcp = await mcpRepo(first);
  const diff = await diffRepo(last, 8);

  const md = [
    `# bin/qa all — ${new Date().toISOString()}`,
    `\nBinary: ${process.env.ULSP_BIN || 'build/dev/ulsp'}\n`,
    '## Smoke\n',
    smokeTables(smoke),
    '\n## MCP\n',
    mcpTables(mcp),
    '\n## Differential vs codegraph\n',
    diffTables(diff),
    '',
  ].join('\n');
  await Bun.write(join(out, 'all.md'), md);
  await Bun.write(join(out, 'all.json'), `${JSON.stringify({ smoke, mcp, diff }, null, 2)}\n`);
  console.log(`\n${md}`);
  const failed =
    smoke.flatMap((r) => r.checks).filter((c) => c.verdict === 'fail').length +
    mcp.checks.filter((c) => c.verdict === 'fail').length;
  if (failed) warn(`${failed} failed checks — ${out}/all.md`);
  else ok(`all clean — ${out}/all.md`);
  return failed ? 1 : 0;
}
