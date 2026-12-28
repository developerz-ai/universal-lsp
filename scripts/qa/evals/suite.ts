/**
 * Eval suites as data (evals/suites/*.json; plan 101 slice 22 §Agent evals). A suite
 * names a corpus repo at its pinned commit, so a question always means the same
 * code; repos are not re-declared here — tests/corpus/manifest.json is the one pin.
 *
 * Pure: validation, exact checks and transcript parsing. The runner shells out.
 */
import type { CorpusRepo } from '../corpus-manifest.ts';

export const ARMS = ['grep-baseline', 'codegraph', 'ulsp'] as const;
export type Arm = (typeof ARMS)[number];

/** A deterministic check on the final answer; the rubric is for the judge, these are not. */
export type ExactCheck =
  | { contains: string }
  | { matches: string }
  | { notContains: string }
  | { field: string; equals: string }
  /** `printed`: each of them as the test runner prints it, in their order: as good as the name. */
  | { field: string; setEquals: string[]; printed?: string[] }
  | { field: string; contains: string }
  | { field: string; includes: string };

export interface EvalCase {
  id: string;
  question: string;
  /** Path under evals/, read by the judge. */
  rubric: string;
  exact: ExactCheck[];
}

export interface Suite {
  name: string;
  /** `<corpus name>@<first 12 of the pinned commit>`, or `<name>@self` for this repo. */
  repo: string;
  cases: EvalCase[];
}

const ID = /^[a-z0-9][a-z0-9-]*$/;

export function validateSuite(
  s: Suite,
  corpus: CorpusRepo[],
  rubricExists: (p: string) => boolean,
): string[] {
  const out: string[] = [];
  const at = `suite ${s.name ?? '?'}`;
  if (!ID.test(s.name ?? '')) out.push(`${at}: name must match ${ID}`);
  const [name, pin] = (s.repo ?? '').split('@');
  const row = corpus.find((r) => r.name === name);
  if (!row) out.push(`${at}: repo "${name}" is not in tests/corpus/manifest.json`);
  else if (row.self ? pin !== 'self' : !row.commit || pin !== row.commit.slice(0, 12)) {
    out.push(
      `${at}: repo pin "${pin}" does not match the corpus (${row.self ? 'self' : row.commit?.slice(0, 12)})`,
    );
  }
  if (!Array.isArray(s.cases) || s.cases.length === 0) out.push(`${at}: no cases`);
  const seen = new Set<string>();
  for (const c of s.cases ?? []) {
    const where = `${at} case ${c.id ?? '?'}`;
    if (!ID.test(c.id ?? '')) out.push(`${where}: id must match ${ID}`);
    if (seen.has(c.id)) out.push(`${where}: duplicate id`);
    seen.add(c.id);
    if (!c.question?.trim()) out.push(`${where}: empty question`);
    if (!c.rubric || !rubricExists(c.rubric))
      out.push(`${where}: rubric ${c.rubric} not found under evals/`);
    if (!Array.isArray(c.exact) || c.exact.length === 0)
      out.push(`${where}: needs at least one exact check`);
    for (const e of c.exact ?? []) {
      if (typeof e !== 'object' || e === null || Array.isArray(e)) {
        out.push(`${where}: exact check must be an object`);
        continue;
      }
      const operators = ['contains', 'matches', 'notContains', 'equals', 'setEquals', 'includes'];
      if (operators.filter((operator) => Object.hasOwn(e, operator)).length !== 1) {
        out.push(`${where}: exact check needs exactly one operator: ${operators.join(' / ')}`);
        continue;
      }
      if ('printed' in e && !('setEquals' in e && printsEach(e.printed, e.setEquals)))
        out.push(
          `${where}: printed needs each name of setEquals, in order, as its runner prints it`,
        );
      if ('matches' in e) {
        if ('field' in e || typeof e.matches !== 'string') {
          out.push(`${where}: matches needs a string regex and no field`);
          continue;
        }
        if (!isRegex(e.matches)) out.push(`${where}: bad regex ${e.matches}`);
      } else if ('field' in e) {
        if (
          typeof e.field !== 'string' ||
          !e.field.trim() ||
          !('equals' in e
            ? typeof e.equals === 'string'
            : 'setEquals' in e
              ? Array.isArray(e.setEquals) && e.setEquals.every((v) => typeof v === 'string')
              : 'contains' in e
                ? typeof e.contains === 'string'
                : 'includes' in e && typeof e.includes === 'string')
        )
          out.push(
            `${where}: field checks need a field and string equals / includes / contains or string-array setEquals`,
          );
      } else if (
        !('contains' in e
          ? typeof e.contains === 'string'
          : 'notContains' in e && typeof e.notContains === 'string')
      ) {
        out.push(`${where}: text checks need string contains / matches / notContains`);
      }
    }
  }
  return out;
}

/** `Actors::scheduler#test_0002_can schedule` is `can schedule`. */
function printsEach(printed: unknown, names: unknown): boolean {
  return (
    Array.isArray(printed) &&
    Array.isArray(names) &&
    printed.length === names.length &&
    printed.every(
      (p, i) => typeof p === 'string' && /^.+#test_\d{4}_/.exec(p)?.[0] + names[i] === p,
    )
  );
}

function isRegex(text: unknown): boolean {
  if (typeof text !== 'string') return false;
  try {
    new RegExp(text);
    return true;
  } catch {
    return false;
  }
}

export function isNonblankAnswer(answer: unknown): answer is string {
  return typeof answer === 'string' && /[^\p{White_Space}\uFEFF]/u.test(answer);
}

/** Missing truths are independent of format errors and invented entries. */
export function gradeExact(
  answer: string,
  checks: ExactCheck[],
): {
  missed: string[];
  diagnostics: string[];
  exactFailures: string[];
} {
  const failures: string[] = [];
  const missed: string[] = [];
  const diagnostics = new Set<string>();
  const miss = (message: string, legacy = true) => {
    missed.push(message);
    if (legacy) failures.push(message);
  };
  const diagnose = (message: string, legacy = true) => {
    diagnostics.add(message);
    if (legacy) failures.push(message);
  };
  const parseError = 'answer must be a JSON object';
  let fields: Record<string, unknown> | undefined;
  if (checks.some((c) => 'field' in c)) {
    try {
      const parsed: unknown = JSON.parse(
        answer
          .trim()
          .replace(/^```(?:json)?\s*\n/, '')
          .replace(/\n?```$/, ''),
      );
      if (typeof parsed !== 'object' || parsed === null || Array.isArray(parsed))
        diagnose(parseError);
      else fields = Object.fromEntries(Object.entries(parsed));
    } catch {
      diagnose(parseError);
    }
  }
  for (const c of checks) {
    if ('field' in c) {
      const value = fields && Object.hasOwn(fields, c.field) ? fields[c.field] : undefined;
      if (fields && ('equals' in c || 'contains' in c) && typeof value !== 'string')
        diagnose(`${c.field} must be a string`, false);
      if ('equals' in c && value !== c.equals)
        miss(`${c.field} must equal ${JSON.stringify(c.equals)}`);
      if ('contains' in c && (typeof value !== 'string' || !value.includes(c.contains)))
        miss(`${c.field} must contain ${JSON.stringify(c.contains)}`);
      if ('setEquals' in c || 'includes' in c) {
        const valid = Array.isArray(value) && value.every((v) => typeof v === 'string');
        if (fields && !valid) diagnose(`${c.field} must be a string array`, 'setEquals' in c);
        if ('setEquals' in c) {
          const named = (v: string) => c.setEquals[c.printed?.indexOf(v) ?? -1] ?? v;
          const given: string[] = valid ? value.map(named) : [];
          // Invalid arrays earn no credit, even if some elements match.
          for (const expected of new Set(c.setEquals))
            if (!given.includes(expected))
              miss(`${c.field} missing ${JSON.stringify(expected)}`, valid);
          for (const unexpected of new Set(given))
            if (!c.setEquals.includes(unexpected))
              diagnose(`${c.field} unexpected ${JSON.stringify(unexpected)}`);
        } else if (!valid || !value.includes(c.includes)) {
          miss(`${c.field} must list ${JSON.stringify(c.includes)}`);
        }
      }
    }
    if (!('field' in c) && 'contains' in c && !answer.includes(c.contains))
      miss(`missing "${c.contains}"`);
    if ('notContains' in c && answer.includes(c.notContains))
      diagnose(`contains "${c.notContains}"`);
    if ('matches' in c && !new RegExp(c.matches).test(answer)) miss(`no match for /${c.matches}/`);
  }
  return {
    missed,
    diagnostics: [...diagnostics],
    exactFailures: diagnostics.has(parseError) ? [parseError] : failures,
  };
}

/** Compatibility view, including format errors and unexpected entries. */
export function exactFailures(answer: string, checks: ExactCheck[]): string[] {
  return gradeExact(answer, checks).exactFailures;
}

export interface RunRecord {
  answer: string;
  toolCalls: Record<string, number>;
  /** Share of tool calls that went to the arm's MCP server (adoption rate). */
  mcpShare: number;
  inputTokens: number;
  outputTokens: number;
  cacheReadTokens: number;
  costUsd: number | null;
  wallMs: number;
  turns: number | null;
  isError: boolean;
  /** How the session ended: `success`, `error_max_turns`, …; null when it was killed. */
  ended: string | null;
  /** Every tool the session had, as it said at its start. */
  tools: string[];
}

export interface ResultCounts {
  toolCalls?: number;
  tokens?: number;
  record?: Partial<
    Pick<RunRecord, 'toolCalls' | 'inputTokens' | 'outputTokens' | 'cacheReadTokens'>
  > | null;
}

/** One interpretation of flattened and transcript-only counts for validation and display. */
export function resultTotals(row: ResultCounts): { toolCalls: number; tokens: number } {
  return {
    toolCalls:
      row.toolCalls ?? Object.values(row.record?.toolCalls ?? {}).reduce((a, b) => a + b, 0),
    tokens:
      row.tokens ??
      (row.record?.inputTokens ?? 0) +
        (row.record?.outputTokens ?? 0) +
        (row.record?.cacheReadTokens ?? 0),
  };
}

/** Parses `claude -p --output-format stream-json --verbose` lines into one record. */
export function parseTranscript(
  stdout: string,
  wallMs: number,
  mcpPrefix: string | null,
): RunRecord {
  const rec: RunRecord = {
    answer: '',
    toolCalls: {},
    mcpShare: 0,
    inputTokens: 0,
    outputTokens: 0,
    cacheReadTokens: 0,
    costUsd: null,
    wallMs,
    turns: null,
    isError: true,
    ended: null,
    tools: [],
  };
  for (const line of stdout.split('\n')) {
    if (!line.trim().startsWith('{')) continue;
    let ev: Record<string, unknown>;
    try {
      ev = JSON.parse(line);
    } catch {
      continue;
    }
    if (ev.type === 'system' && ev.subtype === 'init') {
      rec.tools = (ev.tools as string[]) ?? [];
    } else if (ev.type === 'assistant') {
      const content = (ev.message as { content?: unknown[] })?.content ?? [];
      for (const block of content as Array<{ type?: string; name?: string }>) {
        if (block.type === 'tool_use' && block.name) {
          rec.toolCalls[block.name] = (rec.toolCalls[block.name] ?? 0) + 1;
        }
      }
    } else if (ev.type === 'result') {
      rec.answer = String(ev.result ?? '');
      rec.isError = ev.is_error === true || ev.subtype !== 'success';
      rec.ended = typeof ev.subtype === 'string' ? ev.subtype : null;
      rec.turns = typeof ev.num_turns === 'number' ? ev.num_turns : null;
      rec.costUsd = typeof ev.total_cost_usd === 'number' ? ev.total_cost_usd : null;
      const u = (ev.usage ?? {}) as Record<string, number>;
      rec.inputTokens = (u.input_tokens ?? 0) + (u.cache_creation_input_tokens ?? 0);
      rec.cacheReadTokens = u.cache_read_input_tokens ?? 0;
      rec.outputTokens = u.output_tokens ?? 0;
    }
  }
  const total = Object.values(rec.toolCalls).reduce((a, b) => a + b, 0);
  const mcp = mcpPrefix
    ? Object.entries(rec.toolCalls)
        .filter(([n]) => n.startsWith(mcpPrefix))
        .reduce((a, [, v]) => a + v, 0)
    : 0;
  rec.mcpShare = total ? mcp / total : 0;
  return rec;
}

/**
 * What a recorded answer was graded against, saved with every row by
 * `bin/qa evals`: the question as asked, the rubric's path, and a sha256 of the
 * rubric's text. `bin/qa judge` grades a row only while the current suite still
 * matches (`staleGrading` in judge.ts).
 */
export interface GradingInputs {
  question: string;
  rubric: string;
  rubricSha256: string;
}

export function gradingInputs(c: EvalCase, rubricText: string): GradingInputs {
  return {
    question: c.question,
    rubric: c.rubric,
    rubricSha256: new Bun.CryptoHasher('sha256').update(rubricText).digest('hex'),
  };
}
