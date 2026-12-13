#!/usr/bin/env bun
/**
 * Runs every repo guard. Wired into `bin/check` AND into CI's own job — a guard
 * whose subject is the whole tree must never have its execution gated on a
 * subset of the tree, or the required check goes green over the one diff shape
 * that breaks it.
 *
 * Guards are DISCOVERED from this directory, not listed (loadGuards in
 * scripts/lib/guard.ts): a registry is a file somebody has to remember to update.
 */
import { cli } from '../lib/cli.ts';
import { formatFinding, loadGuards } from '../lib/guard.ts';
import { fail, ok, step } from '../lib/log.ts';

cli({ usage: 'bun run scripts/lint/index.ts', about: 'Run every repo guard over the whole tree.' });

const guards = await loadGuards();
step(`Guards (${guards.length})`);

let failed = 0;
for (const guard of guards) {
  const findings = await guard.run();
  if (findings.length === 0) {
    ok(`${guard.name} — ${guard.describe}`);
    continue;
  }
  failed += findings.length;
  fail(`${guard.name} — ${findings.length} violation${findings.length === 1 ? '' : 's'}`);
  for (const f of findings) console.error(`   ${formatFinding(f)}`);
}

process.exit(failed === 0 ? 0 : 1);
