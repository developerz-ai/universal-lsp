/**
 * The offline eval harness's pure half (bench/evals/run.ts drives it; plan 101 slice
 * 21 "measured in the eval harness"). No model is called: each arm is a scripted
 * agent strategy, so a run is free, reproducible and runnable on a plane.
 *
 * - grep-read: what an agent without ulsp does first — one Grep listing matching files
 *   (Claude Code's default `files_with_matches`), then a Read of the `readFiles` files
 *   with the most matches (Read's default: the first 2000 lines, `cat -n` numbered).
 * - ulsp: one `ulsp explore <query>`.
 * - codegraph: one `codegraph explore <query>`, when installed.
 *
 * A task is answered when every expected fact (a path, a definition line) appears in
 * what the arm returned. Tokens are `ceil(bytes / 3.6)` (docs/engine/mcp.md).
 */
import { median } from '../lib/stats.ts';

export const OFFLINE_ARMS = ['grep-read', 'ulsp', 'codegraph'] as const;
export type OfflineArm = (typeof OFFLINE_ARMS)[number];

export interface EvalTask {
  id: string;
  /** What the question exercises; reported, not scored differently. */
  kind: 'definition' | 'callers' | 'concept';
  /** The `explore` query (ulsp, codegraph). */
  query: string;
  /** The regex the grep-read agent searches for (ripgrep syntax). */
  grep: string;
  /** Facts the answer must contain verbatim: repo-relative paths, definition lines. */
  expect: string[];
}

export interface TaskSet {
  name: string;
  /** `self` (this checkout), or a path relative to the main checkout's parent. */
  repo: string;
  tasks: EvalTask[];
}

const ID = /^[a-z0-9][a-z0-9-]*$/;
const KINDS = new Set(['definition', 'callers', 'concept']);

export function validateTaskSet(s: TaskSet): string[] {
  const out: string[] = [];
  const at = `task set ${s.name ?? '?'}`;
  if (!ID.test(s.name ?? '')) out.push(`${at}: name must match ${ID}`);
  if (!s.repo?.trim()) out.push(`${at}: repo is empty (self, or a sibling path)`);
  if (!Array.isArray(s.tasks) || s.tasks.length === 0) out.push(`${at}: no tasks`);
  const seen = new Set<string>();
  for (const t of s.tasks ?? []) {
    const where = `${at} task ${t.id ?? '?'}`;
    if (!ID.test(t.id ?? '')) out.push(`${where}: id must match ${ID}`);
    if (seen.has(t.id)) out.push(`${where}: duplicate id`);
    seen.add(t.id);
    if (!KINDS.has(t.kind)) out.push(`${where}: kind must be one of ${[...KINDS].join(', ')}`);
    if (!t.query?.trim()) out.push(`${where}: empty query`);
    if (!t.grep?.trim()) out.push(`${where}: empty grep`);
    else {
      try {
        new RegExp(t.grep);
      } catch {
        out.push(`${where}: grep is not a regex: ${t.grep}`);
      }
    }
    if (!Array.isArray(t.expect) || t.expect.length === 0 || t.expect.some((e) => !e?.trim()))
      out.push(`${where}: expect needs at least one non-empty fact`);
  }
  return out;
}

export function tokens(text: string): number {
  return Math.ceil(Buffer.byteLength(text, 'utf8') / 3.6);
}

/** Expected facts absent from `answer`. */
export function missingFacts(answer: string, expect: string[]): string[] {
  return expect.filter((fact) => !answer.includes(fact));
}

/**
 * `rg --count` output (`path:count` per line) → the files a grep-read agent opens:
 * most matches first, then path order, at most `limit`.
 */
export function filesToRead(rgCount: string, limit: number): string[] {
  const rows: Array<{ path: string; count: number }> = [];
  for (const line of rgCount.split('\n')) {
    const m = /^(.*):(\d+)$/.exec(line.trim());
    if (m) rows.push({ path: (m[1] as string).replace(/^\.\//, ''), count: Number(m[2]) });
  }
  rows.sort((a, b) => b.count - a.count || (a.path < b.path ? -1 : a.path > b.path ? 1 : 0));
  return rows.slice(0, limit).map((r) => r.path);
}

/** What Claude Code's Read returns for a file: the first 2000 lines, numbered. */
export function readView(path: string, content: string, maxLines = 2000): string {
  const lines = content.split('\n');
  if (lines.at(-1) === '') lines.pop();
  const shown = lines
    .slice(0, maxLines)
    .map((l, i) => `${String(i + 1).padStart(6)}\t${l}`)
    .join('\n');
  return `${path}\n${shown}\n`;
}

export interface ArmResult {
  set: string;
  task: string;
  arm: OfflineArm;
  /** Tool calls the strategy made. */
  calls: number;
  /** Everything the agent would read, concatenated. */
  output: string;
  wallMs: number;
  missing: string[];
  /** Why the arm did not run (not installed), when it did not. */
  skipped?: string;
}

export interface ArmSummary {
  arm: OfflineArm;
  tasks: number;
  answered: number;
  meanCalls: number;
  medianTokens: number;
  totalTokens: number;
  /** Total tokens over answered tasks: what one correct answer costs. */
  tokensPerAnswer: number | null;
  medianWallMs: number;
}

export function summarize(results: ArmResult[]): ArmSummary[] {
  const out: ArmSummary[] = [];
  for (const arm of OFFLINE_ARMS) {
    const rs = results.filter((r) => r.arm === arm && !r.skipped);
    if (rs.length === 0) continue;
    const toks = rs.map((r) => tokens(r.output));
    const answered = rs.filter((r) => r.missing.length === 0).length;
    const total = toks.reduce((a, b) => a + b, 0);
    out.push({
      arm,
      tasks: rs.length,
      answered,
      meanCalls: rs.reduce((a, r) => a + r.calls, 0) / rs.length,
      medianTokens: median(toks),
      totalTokens: total,
      tokensPerAnswer: answered ? Math.round(total / answered) : null,
      medianWallMs: median(rs.map((r) => r.wallMs)),
    });
  }
  return out;
}

/** The PreToolUse event Claude Code sends the hook for a Grep. */
export function grepEvent(pattern: string, cwd: string): string {
  return JSON.stringify({
    session_id: 'eval',
    hook_event_name: 'PreToolUse',
    cwd,
    tool_name: 'Grep',
    tool_input: { pattern },
  });
}
