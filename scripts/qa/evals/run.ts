/**
 * `bin/qa evals [--dry-run] [--suite name] [--arm a] [--limit n] [--model m]`
 *
 * Runs each eval question headless (`claude -p`) once per arm — grep-baseline (no
 * MCP), codegraph, ulsp — each in its own scratch copy of the suite's pinned repo,
 * and records tokens, tool calls, MCP adoption, wall time and the answer to JSON.
 * `--dry-run` validates the suites and stops: no model call, no copy.
 *
 * DEV-ONLY and never in the gate (plan 101 slice 22): model calls cost money and
 * are not reproducible. Judging answers against the rubric is `bin/qa judge` over
 * the JSON this writes; the exact checks run here.
 */
import { existsSync, readdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { has, run } from '../../lib/cmd.ts';
import { ok, step, warn } from '../../lib/log.ts';
import { resolveTarget } from '../corpus.ts';
import { type CorpusRepo, loadManifest } from '../corpus-manifest.ts';
import { intFlag, parseArgs } from '../lib/args.ts';
import { REPO_ROOT, reportDir, Scratch, ulspBin, writeReport } from '../lib/paths.ts';
import { timed } from '../lib/proc.ts';
import { QaError } from '../lib/stats.ts';
import { markdownTable, ms } from '../lib/table.ts';
import { ulsp } from '../lib/ulsp.ts';
import { copyFiles, snapshotIdentity, snapshotTree } from '../lib/workspace.ts';
import {
  ARMS,
  type Arm,
  type EvalCase,
  exactFailures,
  type GradingInputs,
  gradingInputs,
  parseTranscript,
  type RunRecord,
  type Suite,
  validateSuite,
} from './suite.ts';

const EVALS = join(REPO_ROOT, 'evals');
const BUILTIN_READ_TOOLS = ['Read', 'Grep', 'Glob'];
const CALL_TIMEOUT_MS = 10 * 60_000;

export interface ArmSetup {
  /** `--mcp-config` JSON. */
  config: {
    mcpServers: Record<string, { command: string; args: string[]; env?: Record<string, string> }>;
  };
  allowedTools: string[];
  /** Tool-name prefix of this arm's MCP server, for the adoption rate. */
  mcpPrefix: string | null;
}

export function armSetup(arm: Arm, ulspBinPath: string, cacheHome: string): ArmSetup {
  switch (arm) {
    case 'grep-baseline':
      return { config: { mcpServers: {} }, allowedTools: BUILTIN_READ_TOOLS, mcpPrefix: null };
    case 'codegraph':
      return {
        config: { mcpServers: { codegraph: { command: 'codegraph', args: ['serve', '--mcp'] } } },
        allowedTools: [...BUILTIN_READ_TOOLS, 'mcp__codegraph'],
        mcpPrefix: 'mcp__codegraph__',
      };
    case 'ulsp':
      return {
        config: {
          mcpServers: {
            ulsp: {
              command: ulspBinPath,
              args: ['serve', '--mcp', '--no-daemon'],
              env: { XDG_CACHE_HOME: cacheHome },
            },
          },
        },
        allowedTools: [...BUILTIN_READ_TOOLS, 'mcp__ulsp'],
        mcpPrefix: 'mcp__ulsp__',
      };
  }
}

export async function loadSuites(): Promise<{
  suites: Suite[];
  errors: string[];
  corpus: CorpusRepo[];
}> {
  const corpus = (await loadManifest()).repos;
  const suites: Suite[] = [];
  const errors: string[] = [];
  for (const f of readdirSync(join(EVALS, 'suites'))
    .filter((x) => x.endsWith('.json'))
    .sort()) {
    const s = (await Bun.file(join(EVALS, 'suites', f)).json()) as Suite;
    if (`${s.name}.json` !== f)
      errors.push(`evals/suites/${f}: name "${s.name}" must match the file name`);
    errors.push(...validateSuite(s, corpus, (p) => existsSync(join(EVALS, p))));
    suites.push(s);
  }
  return { suites, errors, corpus };
}

/** Full pinned corpus revision, or this checkout's Git revision for the self suite. */
export async function suiteRevision(suite: Suite, corpus: CorpusRepo[]): Promise<string> {
  const name = suite.repo.split('@', 1)[0];
  const row = corpus.find((r) => r.name === name);
  if (row?.self) {
    const head = await run(['git', 'rev-parse', '--verify', 'HEAD'], REPO_ROOT);
    if (head.code === 0 && /^[0-9a-f]{40,64}$/.test(head.stdout.trim())) return head.stdout.trim();
  }
  if (row?.commit) return row.commit;
  throw new QaError(`${suite.name}: cannot read a corpus revision for ${suite.repo}`);
}

interface Row extends Partial<GradingInputs> {
  suite: string;
  repo: string;
  revision: string;
  sourceSha256: string;
  case: string;
  arm: Arm;
  record: RunRecord | null;
  exactFailures: string[];
  skipped?: string;
}

/** Grading metadata for each selected case, captured before any arm runs. */
export async function snapshotGrading(
  suites: Suite[],
  limit: number,
  readRubric = (path: string) => Bun.file(join(EVALS, path)).text(),
): Promise<Map<EvalCase, GradingInputs>> {
  const rubrics = new Map<string, string>();
  const inputs = new Map<EvalCase, GradingInputs>();
  for (const suite of suites) {
    for (const c of suite.cases.slice(0, limit)) {
      let text = rubrics.get(c.rubric);
      if (text === undefined) {
        text = await readRubric(c.rubric);
        rubrics.set(c.rubric, text);
      }
      inputs.set(c, gradingInputs(c, text));
    }
  }
  return inputs;
}

export async function evalsMain(args: string[]): Promise<number> {
  const p = parseArgs(args, ['--suite', '--arm', '--limit', '--model'], ['--dry-run']);
  const { suites, errors, corpus } = await loadSuites();
  if (errors.length) throw new QaError(`eval suites are invalid:\n  ${errors.join('\n  ')}`);
  const arm = p.values['--arm'];
  if (arm !== undefined && !ARMS.includes(arm as Arm))
    throw new QaError(`--arm must be one of ${ARMS.join(', ')}`);
  const arms = arm ? [arm as Arm] : [...ARMS];
  const chosen = suites.filter((s) => !p.values['--suite'] || s.name === p.values['--suite']);
  if (chosen.length === 0) throw new QaError(`no suite named ${p.values['--suite']}`);
  const limit = intFlag(p, '--limit', Number.MAX_SAFE_INTEGER);

  if (p.switches.has('--dry-run')) {
    console.log(
      markdownTable(
        ['suite', 'repo', 'cases', 'arms'],
        chosen.map((s) => [s.name, s.repo, s.cases.length, arms.join(' ')]),
      ),
    );
    ok(`${chosen.length} suites valid — no model was called`);
    return 0;
  }
  if (!(await has('claude'))) {
    warn('evals skipped: the `claude` CLI is not installed');
    return 0;
  }
  const inputs = await snapshotGrading(chosen, limit);
  const rows: Row[] = [];
  for (const suite of chosen) {
    const target = await resolveTarget(suite.repo.split('@')[0] as string);
    const revision = await suiteRevision(suite, corpus);
    using scratch = new Scratch(`evals-${suite.name}`);
    const source = await snapshotTree(target.root, join(scratch.dir, 'source'), target.subdir);
    const sourceSha256 = await snapshotIdentity(source.root, source.files);
    for (const a of arms) {
      const root = join(scratch.dir, a, target.subdir ?? '');
      copyFiles(source.root, source.files, root);
      const cacheHome = join(scratch.dir, `cache-${a}`);
      if (a === 'ulsp') {
        const init = await ulsp(
          { bin: ulspBin(), root, cacheHome, scratch: scratch.dir, timeoutMs: CALL_TIMEOUT_MS },
          'init',
        );
        if (init.problem) throw new QaError(`ulsp arm: init failed: ${init.problem}`);
      }
      if (a === 'codegraph') {
        if (!(await has('codegraph'))) {
          for (const c of suite.cases.slice(0, limit))
            rows.push({
              suite: suite.name,
              repo: suite.repo,
              revision,
              sourceSha256,
              case: c.id,
              arm: a,
              record: null,
              exactFailures: [],
              skipped: 'codegraph not installed',
            });
          continue;
        }
        await timed(['codegraph', 'init', '-y', root], {
          scratch: scratch.dir,
          timeoutMs: CALL_TIMEOUT_MS,
        });
      }
      const setup = armSetup(a, a === 'ulsp' ? ulspBin() : '', cacheHome);
      const cfg = join(scratch.dir, `mcp-${a}.json`);
      writeFileSync(cfg, JSON.stringify(setup.config));
      for (const c of suite.cases.slice(0, limit)) {
        step(`${suite.name}/${c.id} — ${a}`);
        const argv = [
          'claude',
          '-p',
          c.question,
          '--output-format',
          'stream-json',
          '--verbose',
          '--strict-mcp-config',
          '--mcp-config',
          cfg,
          '--allowedTools',
          setup.allowedTools.join(','),
          '--no-session-persistence',
        ];
        if (p.values['--model']) argv.push('--model', p.values['--model']);
        const t = await timed(argv, {
          cwd: root,
          scratch: scratch.dir,
          timeoutMs: CALL_TIMEOUT_MS,
        });
        const record = parseTranscript(t.stdout, t.ms, setup.mcpPrefix);
        const grading = inputs.get(c);
        if (grading === undefined)
          throw new QaError(`missing grading inputs for ${suite.name}/${c.id}`);
        rows.push({
          suite: suite.name,
          repo: suite.repo,
          revision,
          sourceSha256,
          case: c.id,
          arm: a,
          ...grading,
          record,
          exactFailures: exactFailures(record.answer, c.exact),
        });
      }
    }
  }
  const out = reportDir(new Date());
  writeReport(join(out, 'evals.json'), rows);
  console.log(
    markdownTable(
      ['suite', 'case', 'arm', 'in tok', 'out tok', 'tool calls', 'MCP share', 'wall', 'exact'],
      rows.map((r) => [
        r.suite,
        r.case,
        r.arm,
        r.record ? r.record.inputTokens + r.record.cacheReadTokens : null,
        r.record?.outputTokens,
        r.record ? Object.values(r.record.toolCalls).reduce((x, y) => x + y, 0) : null,
        r.record ? `${Math.round(r.record.mcpShare * 100)}%` : null,
        r.record ? ms(r.record.wallMs) : (r.skipped ?? null),
        r.record ? (r.exactFailures.length ? r.exactFailures.join('; ') : 'pass') : null,
      ]),
    ),
  );
  ok(`eval records in ${out}/evals.json`);
  return rows.some((r) => r.record?.isError) ? 1 : 0;
}
