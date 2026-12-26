/**
 * Tasks as data (evals/tasks/*.json, issue #445): questions an agent gets before it changes
 * code, each with an answer a program can check. A set names a corpus repo at its pinned
 * commit, so its paths and lines stay true; `bin/qa truth` computes or verifies them.
 *
 * Pure: validation, the question as asked, answer parsing, scoring and the summary.
 */
import type { CorpusRepo } from '../corpus-manifest.ts';

/**
 * `ulsp` is the server alone, as a committed `.mcp.json` gives it to everybody;
 * `ulsp-told` adds the instructions we ask people to paste into their CLAUDE.md
 * (packaging/agents/claude-code/CLAUDE.md).
 */
export const TASK_ARMS = ['grep-baseline', 'ulsp', 'ulsp-told'] as const;
export type TaskArm = (typeof TASK_ARMS)[number];

export const TASK_KINDS = ['tests', 'callers', 'definition', 'unused'] as const;
export type TaskKind = (typeof TASK_KINDS)[number];

/** The definition a task is about, for `bin/qa truth` to break or to listen in on. */
export interface Method {
  file: string;
  line: number;
  name: string;
  /** The line its body opens on, when the signature takes more than one. */
  opens?: number;
}

export interface Task {
  id: string;
  kind: TaskKind;
  question: string;
  /**
   * tests: the test files that fail when the method raises. callers: every call, as
   * `path:line`. definition: the lines that count as right. unused: every use, so `[]` is
   * a method nothing uses.
   */
  truth: string[];
  method?: Method;
  /** callers: a regex on `path:line`, the part of the repo the question asks about. */
  scope?: string;
  /** Other names the uses go by. */
  aliases?: string[];
  /** What a reader of the truth should know. */
  note?: string;
}

/** How `bin/qa truth` runs the repo's own tests, in a scratch copy. */
export interface TestRun {
  /** Glob of the test files. */
  files: string;
  /** Commands that install what the tests need, inside the copy. */
  prepare: string[][];
  /** `{scratch}` is a directory beside the copy. */
  env?: Record<string, string>;
  /** One command per file when it holds `{file}`; one for all of them otherwise. */
  run: string[];
  /** Needed without `{file}`: a regex whose first group is a failing file in the output. */
  failing?: string;
  /** Test files that fail on the untouched pin, on a current runtime: they score nothing. */
  failingBefore: string[];
  /** First statement of a method broken on purpose. */
  break: string;
  /** First statement of a method that writes its caller's `path:line` to `{log}`. */
  record: string;
}

export interface TaskSet {
  name: string;
  /** `<corpus name>@<first 12 of the pinned commit>`. */
  repo: string;
  tests: TestRun;
  tasks: Task[];
}

const ID = /^[a-z0-9][a-z0-9-]*$/;
const PLACE = /^[^\s:]+:[1-9]\d*$/;

export function validateTaskSet(s: TaskSet, corpus: CorpusRepo[]): string[] {
  const out: string[] = [];
  const at = `task set ${s.name ?? '?'}`;
  if (!ID.test(s.name ?? '')) out.push(`${at}: name must match ${ID}`);
  const [name, pin] = (s.repo ?? '').split('@');
  const commit = corpus.find((r) => r.name === name)?.commit?.slice(0, 12);
  if (!commit) out.push(`${at}: repo "${name}" is not a pinned row of tests/corpus/manifest.json`);
  else if (pin !== commit)
    out.push(
      `${at}: written for ${name}@${pin}, the corpus pins ${commit}: verify every truth anew`,
    );
  if (!s.tests?.run?.some((a) => a.includes('{file}')) && !s.tests?.failing)
    out.push(`${at}: tests.run needs {file}, or tests.failing to name the failing files`);
  if (!s.tasks?.length) out.push(`${at}: no tasks`);
  const seen = new Set<string>();
  for (const t of s.tasks ?? []) {
    const where = `${at} task ${t.id ?? '?'}`;
    if (!ID.test(t.id ?? '')) out.push(`${where}: id must match ${ID}`);
    if (seen.has(t.id)) out.push(`${where}: duplicate id`);
    seen.add(t.id);
    if (!TASK_KINDS.includes(t.kind)) out.push(`${where}: kind must be ${TASK_KINDS.join(', ')}`);
    if (!t.question?.trim()) out.push(`${where}: empty question`);
    if (!Array.isArray(t.truth) || (t.truth.length === 0 && t.kind !== 'unused'))
      out.push(`${where}: only an unused method has an empty truth`);
    if (new Set(t.truth).size !== t.truth?.length) out.push(`${where}: a truth is listed twice`);
    if (t.kind === 'tests' && !t.method) out.push(`${where}: names no method to break`);
    const places = t.kind === 'tests' ? [] : (t.truth ?? []);
    for (const p of places) if (!PLACE.test(p)) out.push(`${where}: "${p}" is not path:line`);
    for (const p of places)
      if (t.scope && !new RegExp(t.scope).test(p)) out.push(`${where}: ${p} is out of scope`);
  }
  return out;
}

const FORMAT: Record<TaskKind, string> = {
  tests: '{"answer": ["path/to/test_file", ...]}',
  callers:
    '{"answer": ["path/to/file:LINE", ...]}, one entry per call, LINE being the line the called name is on',
  definition: '{"answer": "path/to/file:LINE"}, LINE being the line its definition starts on',
  unused:
    '{"answer": "unused"}, or, when something uses it, {"answer": "path/to/file:LINE"} with one line that does',
};

/** The question as an arm gets it: the same words for every arm, with no word on tools. */
export function promptFor(t: Task): string {
  return `${t.question}

Do not change any file. End your reply with one line of JSON, paths relative to the repository root: ${FORMAT[t.kind]}`;
}

/** The last `{"answer": …}` object in a reply, as a list; null when there is none. */
export function parseAnswer(reply: string): string[] | null {
  const start = [...reply.matchAll(/\{\s*"answer"\s*:/g)].at(-1)?.index;
  if (start === undefined) return null;
  for (let end = reply.indexOf('}', start); end >= 0; end = reply.indexOf('}', end + 1)) {
    let v: unknown;
    try {
      v = (JSON.parse(reply.slice(start, end + 1)) as { answer: unknown }).answer;
    } catch {
      continue; // a `}` inside a string: the object goes on
    }
    const list = Array.isArray(v) ? v : [v];
    return list.every((x) => typeof x === 'string') ? (list as string[]) : null;
  }
  return null;
}

/** `./a.rb:12:5`, `/copy/a.rb:12-14` and `a.rb#L12` are all `a.rb:12`. */
export function normalizePlace(entry: string, root: string): string {
  let p = entry.trim().replaceAll('`', '');
  if (p.startsWith(`${root}/`)) p = p.slice(root.length + 1);
  p = p.replace(/^\.\//, '').replace(/#L(\d+)/, ':$1');
  return p.replace(/:(\d+)([:-]\d+)*$/, ':$1');
}

export interface Verdict {
  /** The whole truth and nothing else. */
  right: boolean;
  /** Lists only. */
  precision: number | null;
  recall: number | null;
  missed: string[];
  extra: string[];
}

/** `answer`: normalized entries, null when the run gave none. `ignore`: entries that score nothing. */
export function score(task: Task, answer: string[] | null, ignore: string[] = []): Verdict {
  const given = [...new Set(answer ?? [])].filter((a) => !ignore.includes(a));
  if (task.kind === 'definition' || task.kind === 'unused') {
    const accepted = task.truth.length ? task.truth : ['unused'];
    const right = given.length === 1 && accepted.includes(given[0] as string);
    const wrong = { missed: accepted, extra: given };
    return { right, precision: null, recall: null, ...(right ? { missed: [], extra: [] } : wrong) };
  }
  const missed = task.truth.filter((t) => !given.includes(t));
  const extra = given.filter((g) => !task.truth.includes(g));
  const hits = given.length - extra.length;
  return {
    right: missed.length === 0 && extra.length === 0,
    precision: given.length ? hits / given.length : 0,
    recall: hits / task.truth.length,
    missed,
    extra,
  };
}

/** One agent run, as `evals/results/*.json` keeps it. */
export interface TaskRow extends Verdict {
  set: string;
  task: string;
  kind: TaskKind;
  model: string;
  arm: TaskArm;
  run: number;
  answer: string[] | null;
  /** `success`, `error_max_turns`, …; `timeout` when the clock ended it. */
  ended: string;
  calls: Record<string, number>;
  /** Every token the model read, over all turns: new, and from the prompt cache. */
  inputTokens: number;
  cacheReadTokens: number;
  outputTokens: number;
  costUsd: number | null;
  wallMs: number;
}

export const callCount = (r: TaskRow) => Object.values(r.calls).reduce((a, b) => a + b, 0);
export const contextTokens = (r: TaskRow) => r.inputTokens + r.cacheReadTokens;

/** Whether the run asked ulsp anything: an arm that has a tool may well not use it. */
export const askedUlsp = (r: TaskRow) =>
  Object.keys(r.calls).some((t) => t.startsWith('mcp__ulsp__'));

export interface TaskSummary {
  group: string;
  arm: TaskArm;
  runs: number;
  right: number;
  asked: number;
  /** Means over the runs whose answer is a list; null without one. */
  precision: number | null;
  recall: number | null;
  /** Means per run. */
  calls: number;
  contextTokens: number;
  outputTokens: number;
  /** Of the runs that told it: one that was cut off did not cost nothing. */
  costUsd: number | null;
  wallMs: number;
}

const mean = (xs: number[]) => xs.reduce((a, b) => a + b, 0) / xs.length;
const meanOf = (xs: Array<number | null>) => {
  const known = xs.filter((x) => x !== null);
  return known.length ? mean(known) : null;
};

/** One line per group and arm: groups in the order the rows name them, the baseline first. */
export function summarizeTasks(rows: TaskRow[], groupOf: (r: TaskRow) => string): TaskSummary[] {
  return [...Map.groupBy(rows, groupOf)].flatMap(([group, all]) =>
    TASK_ARMS.flatMap((arm) => {
      const rs = all.filter((r) => r.arm === arm);
      if (rs.length === 0) return [];
      return {
        group,
        arm,
        runs: rs.length,
        right: rs.filter((r) => r.right).length,
        asked: rs.filter(askedUlsp).length,
        precision: meanOf(rs.map((r) => r.precision)),
        recall: meanOf(rs.map((r) => r.recall)),
        calls: mean(rs.map(callCount)),
        contextTokens: mean(rs.map(contextTokens)),
        outputTokens: mean(rs.map((r) => r.outputTokens)),
        costUsd: meanOf(rs.map((r) => r.costUsd)),
        wallMs: mean(rs.map((r) => r.wallMs)),
      };
    }),
  );
}
