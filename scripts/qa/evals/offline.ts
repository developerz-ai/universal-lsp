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
import { isAbsolute, relative, sep } from 'node:path';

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
  /** `self`, a pinned corpus repo (`chi@0a20a0e3400e`), or a path beside the main checkout. */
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
    // ripgrep judges its own syntax at run time (rgFailure): its dialect is not JavaScript's.
    if (!t.grep?.trim()) out.push(`${where}: empty grep`);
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

export interface RgCount {
  path: string;
  count: number;
}

/**
 * `rg --count --null` output (`path\0count\n` per file; a path may hold `\n` or `:`)
 * → one row per file, `./` dropped.
 */
export function parseRgCount(out: string): RgCount[] {
  const rows: RgCount[] = [];
  for (const m of out.matchAll(/([^\0]*)\0(\d+)\n/g)) {
    rows.push({ path: (m[1] as string).replace(/^\.\//, ''), count: Number(m[2]) });
  }
  return rows;
}

/** The files a grep-read agent opens: most matches first, then path order, at most `limit`. */
export function filesToRead(rows: RgCount[], limit: number): string[] {
  return [...rows]
    .sort((a, b) => b.count - a.count || (a.path < b.path ? -1 : a.path > b.path ? 1 : 0))
    .slice(0, limit)
    .map((r) => r.path);
}

/** Read shows at most this many characters of one line. */
export const READ_LINE_CHARS = 2000;

/**
 * What Claude Code's Read returns for a file: the first 2000 lines, numbered, each
 * cut at 2000 characters. `content` comes from `readLines`, so a huge file costs what Read shows.
 */
export function readView(path: string, content: string, maxLines = 2000): string {
  const lines = content.split('\n');
  if (lines.at(-1) === '') lines.pop();
  const shown = lines
    .slice(0, maxLines)
    .map((l, i) => `${String(i + 1).padStart(6)}\t${l.slice(0, READ_LINE_CHARS)}`)
    .join('\n');
  return `${path}\n${shown}\n`;
}

/**
 * Files in the scratch copy that hold the answers: the task sets and the published
 * results. A grep over the copy would find the expected facts there and score a
 * read of the answer key as a correct answer, so the runner deletes them first.
 */
export function answerKeyPaths(files: string[], taskFiles: string[] = []): string[] {
  return files.filter(
    (f) => f.startsWith('bench/evals/') || f === 'docs/engine/evals.md' || taskFiles.includes(f),
  );
}

/**
 * `files` (absolute) that lie inside `root`, relative to it. Outside means `..` as a
 * whole first segment: a file named `..eval.json` is inside.
 */
export function repoRelative(root: string, files: string[]): string[] {
  return files.flatMap((f) => {
    const rel = relative(root, f);
    const outside = rel === '..' || rel.startsWith(`..${sep}`) || isAbsolute(rel);
    return outside || rel === '' ? [] : [rel.split(sep).join('/')];
  });
}

/**
 * The first `maxLines` lines of a stream of chunks, each cut at `lineChars`, never
 * holding more than one cut line in memory: a 1 GB single-line file costs 2000 chars.
 */
export function readLines(
  chunks: Iterable<string>,
  maxLines = 2000,
  lineChars = READ_LINE_CHARS,
): string {
  const lines: string[] = [];
  let cur = '';
  for (const chunk of chunks) {
    let at = 0;
    while (at < chunk.length) {
      const nl = chunk.indexOf('\n', at);
      const end = nl < 0 ? chunk.length : nl;
      if (cur.length < lineChars)
        cur += chunk.slice(at, Math.min(end, at + lineChars - cur.length));
      if (nl < 0) break;
      lines.push(cur);
      cur = '';
      if (lines.length === maxLines) return `${lines.join('\n')}\n`;
      at = nl + 1;
    }
  }
  if (cur) lines.push(cur);
  return lines.length ? `${lines.join('\n')}\n` : '';
}

/**
 * ripgrep's verdict: 0 matches, 1 no match (a fair miss), anything else a broken
 * search (bad regex, I/O) that must not be scored as an answer.
 */
export function rgFailure(code: number, stderr: string, pattern: string): string | null {
  if (code === 0 || code === 1) return null;
  return `rg exited ${code} on ${JSON.stringify(pattern)}: ${stderr.trim().slice(0, 300)}`;
}

/**
 * `ulsp explore` exit codes (docs/engine/cli.md): 0 an answer, 1 "nothing found" (a
 * fair miss); 2 usage, 3 unusable index, 4 internal error are failures of the run.
 */
export function exploreFailure(
  arm: 'ulsp' | 'codegraph',
  code: number,
  stderr: string,
): string | null {
  const fine = arm === 'ulsp' ? code === 0 || code === 1 : code === 0;
  return fine ? null : `${arm} explore exited ${code}: ${stderr.trim().slice(0, 300)}`;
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
