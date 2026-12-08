#!/usr/bin/env bun
/**
 * `bin/qa <command>` — dev-time QA against real repositories (plan 101 slice 22).
 * Never part of `bin/check` or the PR gate: it needs the network (corpus), docker,
 * codegraph or a model CLI, and its numbers are runner-noisy. The nightly workflow
 * runs the subset that needs none of those extras.
 */
import { fail } from '../lib/log.ts';
import { QaError } from './lib/stats.ts';

export const COMMANDS: Array<[string, string]> = [
  [
    'corpus [list | fetch [--pin] [name...]]',
    'the pinned corpus: list it, fetch + verify tarballs',
  ],
  ['smoke [repo...]', 'init / status / sync / edit-sync / query mix per repo; table + JSON'],
  ['mcp [repo]', 'scripted MCP stdio session: shapes, bad args, cancellation, EOF exit'],
  [
    'diff-codegraph [repo] [--symbols N]',
    'same questions to ulsp and codegraph: Jaccard + triage lists',
  ],
  [
    'soak [minutes] [--repo r] [--clients N]',
    'one MCP process, concurrent clients, edit storm; RSS slope + p99',
  ],
  ['sandbox', 'the test binaries in a container with no compilers, git or network'],
  [
    'evals [--dry-run] [--suite s] [--arm a] [--limit N] [--model m]',
    'agent evals: grep-baseline / codegraph / ulsp arms',
  ],
  ['judge [evals.json] [--model m]', 'score recorded eval answers against their rubrics (blind)'],
  [
    'scip <repo> [--refs N]',
    'definition/reference accuracy vs a SCIP index; gated on tests/corpus/scip/baseline.json',
  ],
  ['all [repo...]', 'smoke on each (default 3), mcp on the first, diff-codegraph on the last'],
];

async function dispatch(cmd: string, args: string[]): Promise<number> {
  switch (cmd) {
    case 'corpus':
      return (await import('./corpus.ts')).corpusMain(args);
    case 'smoke':
      return (await import('./smoke.ts')).smokeMain(args);
    case 'mcp':
      return (await import('./mcp.ts')).mcpMain(args);
    case 'diff-codegraph':
      return (await import('./diff-codegraph.ts')).diffMain(args);
    case 'soak':
      return (await import('./soak.ts')).soakMain(args);
    case 'sandbox':
      return (await import('./sandbox.ts')).sandboxMain(args);
    case 'evals':
      return (await import('./evals/run.ts')).evalsMain(args);
    case 'judge':
      return (await import('./evals/judge.ts')).judgeMain(args);
    case 'scip':
      return (await import('./scip.ts')).scipMain(args);
    case 'all':
      return (await import('./all.ts')).allMain(args);
    default: {
      const width = Math.max(...COMMANDS.map(([c]) => c.length));
      console.log('usage: bin/qa <command>\n');
      for (const [c, what] of COMMANDS) console.log(`  ${c.padEnd(width)}  ${what}`);
      return cmd === 'help' || cmd === '--help' || cmd === '-h' ? 0 : 2;
    }
  }
}

if (import.meta.main) {
  const [cmd = 'help', ...args] = Bun.argv.slice(2);
  try {
    process.exit(await dispatch(cmd, args));
  } catch (e) {
    if (!(e instanceof QaError)) throw e;
    fail(e.message);
    process.exit(2);
  }
}
