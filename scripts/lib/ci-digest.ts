/**
 * The cause of a failed CI job, out of its log. A failed job's log runs to 12 000
 * lines; each recognizer below knows one tool's way of saying "this failed" and keeps
 * only that. Pure functions over the cleaned lines: each is tested on a real capture
 * (scripts/fixtures/ci-logs/).
 */
import { stripVTControlCharacters } from 'node:util';

/** `gh run view --log[-failed]` starts each line with: job TAB step TAB timestamp. */
const PREFIX = /^(?:[^\t]*\t[^\t]*\t)?﻿?(?:\d{4}-\d\d-\d\dT[\d:.]+Z ?)?/;

/** The log as its reader saw it: no prefix, no color codes. */
export const cleanLog = (raw: string) =>
  raw
    .split('\n')
    .map((line) => stripVTControlCharacters(line.replace(/\r$/, '').replace(PREFIX, '')));

const WIDTH = 300;
const clip = (line: string) => (line.length > WIDTH ? `${line.slice(0, WIDTH)}…` : line);

/** `lines`, at most `head` + `tail` of them, a note where the rest was. */
function cap(lines: string[], head: number, tail: number): string[] {
  if (lines.length <= head + tail) return lines;
  const left = lines.length - head - tail;
  // slice(-0) is the whole array: no tail is no tail.
  return [
    ...lines.slice(0, head),
    `… ${left} more line(s)`,
    ...(tail > 0 ? lines.slice(-tail) : []),
  ];
}

/** A JSON block to save, so the re-pin it holds can be applied as printed. */
export interface Saved {
  name: string;
  content: string;
  /** The baseline file the block replaces, when the log names one under bench/baselines/. */
  target?: string;
}

export interface Found {
  lines: string[];
  saved?: Saved[];
}

export type Recognizer = (log: string[]) => Found;

const SECTION = /^--- (.+) ---$/;
const SECTION_END = /^--- end .+ ---$/;

/**
 * A failed gtest's block: its failure lines first (capped), every `--- name ---`
 * diagnostic section our tests print (why_alive, daemon.log) kept, each capped.
 */
function gtestBlock(lines: string[]): string[] {
  const out: string[] = [];
  let plain: string[] = [];
  let section: string[] | undefined;
  const flushPlain = () => {
    out.push(...cap(plain, 20, 5));
    plain = [];
  };
  for (const line of lines) {
    if (section !== undefined) {
      section.push(line);
      if (SECTION_END.test(line)) {
        out.push(...cap(section, 5, 30));
        section = undefined;
      }
    } else if (SECTION.test(line)) {
      flushPlain();
      section = [line];
    } else plain.push(line);
  }
  if (section !== undefined) out.push(...cap(section, 5, 30));
  flushPlain();
  return out;
}

const CTEST_FAILED =
  /^\s*\d+\/\d+ Test +#\d+: .*\*\*\*(Failed|Timeout|Exception|Not Run)|^\s+\d+ - .+ \((Failed|Timeout|SEGFAULT|Subprocess aborted|Exception|Child aborted|ILLEGAL|BUS|OTHER_FAULT)\)/;
const CTEST_SUMMARY = /^\d+% tests passed, [1-9]\d* tests? failed out of \d+/;
const CTEST_PROGRESS = /^\s*(\d+\/\d+ Test +#\d+:|Start +\d+:)/;
const GTEST_RUN = /^\[ RUN {6}\] (\S+)/;
const GTEST_PASS = /^\[ {7}OK \] |^\[ {2}SKIPPED \] /;
const GTEST_FAILED = /^\[ {2}FAILED {2}\] (\S+) \(/;

export const ctest: Recognizer = (log) => {
  const lines: string[] = [];
  let open: { name: string; lines: string[] } | undefined;
  const close = (end: string) => {
    if (open === undefined) return;
    lines.push(...gtestBlock([...open.lines, end]).map((line) => `  ${clip(line)}`));
    open = undefined;
  };
  for (const line of log) {
    const run = GTEST_RUN.exec(line);
    if (run) {
      open = { name: run[1] as string, lines: [line] };
      continue;
    }
    if (open !== undefined && GTEST_PASS.test(line)) open = undefined;
    else if (open !== undefined && GTEST_FAILED.exec(line)?.[1] === open.name) close(line);
    else if (open !== undefined && CTEST_PROGRESS.test(line))
      close('(the test printed no end: it crashed or was killed)');
    else if (open !== undefined) open.lines.push(line);
    if (CTEST_FAILED.test(line) || CTEST_SUMMARY.test(line)) lines.push(clip(line.trim()));
  }
  close('(the log ends inside this test)');
  return { lines };
};

const BUN_RESULT = /^\((pass|fail|skip|todo)\) |^##\[(end)?group\]/;

/** bun prints a failure's error and diff above its `(fail)` line. */
export const bunTest: Recognizer = (log) => {
  const lines: string[] = [];
  const seen = new Set<string>();
  log.forEach((line, i) => {
    if (line.startsWith('(fail) ') && !seen.has(line)) {
      seen.add(line);
      let start = i;
      while (start > 0 && !BUN_RESULT.test(log[start - 1] as string)) start -= 1;
      const above = log.slice(start, i);
      // GitHub repeats an error's text after the annotation it makes of it.
      const annotated = above.findIndex((text) => text.startsWith('##[error]'));
      const why = above.slice(0, annotated < 0 ? above.length : annotated);
      const kept = why.filter((text) => text.trim() !== '');
      lines.push(clip(line), ...cap(kept, 0, 25).map((text) => `  ${clip(text)}`));
    } else if (/^\s*\d+ fail$/.test(line)) lines.push(line.trim());
  });
  return { lines };
};

/** Our gate's `✖` steps (scripts/lib/log.ts) and the indented detail under each. */
export const gate: Recognizer = (log) => {
  const lines: string[] = [];
  log.forEach((line, i) => {
    if (!line.startsWith('✖')) return;
    lines.push(clip(line));
    for (const detail of log.slice(i + 1, i + 16)) {
      if (!/^\s+\S/.test(detail)) break;
      lines.push(clip(detail));
    }
  });
  return { lines };
};

const COMPILER =
  /^\S+?:\d+:\d+: (fatal )?error: |: (fatal )?error [A-Z]+\d+: |undefined reference to |^FAILED: /;
const RUNNER_ROOT =
  /^(\/home\/runner\/work\/[^/]+\/[^/]+\/|\/Users\/runner\/work\/[^/]+\/[^/]+\/|(\.\.\/)+)/;
const BIOME_HEAD = /^(\S+) (\S+) ━━/;

/** clang, gcc, clang-tidy, MSVC and the linker: each error once; biome's `×` findings. */
export const compiler: Recognizer = (log) => {
  const found = new Set<string>();
  log.forEach((line, i) => {
    if (COMPILER.test(line)) found.add(clip(line.replace(RUNNER_ROOT, '').trim()));
    const biome = BIOME_HEAD.exec(line);
    const verdict = log.slice(i + 1, i + 4).find((next) => next.trim() !== '');
    if (biome && verdict?.trim().startsWith('×'))
      found.add(clip(`${biome[1]} ${biome[2]}: ${verdict.trim()}`));
  });
  return { lines: cap([...found], 30, 0) };
};

const BASELINE = /^bench\/baselines\/[\w-]+\.json$/;

const cells = (line: string) =>
  line
    .slice(1, -1)
    .split('|')
    .map((cell) => cell.trim());

/**
 * The perf and micro gates' markdown tables: each row whose verdict is not ok, the
 * line that explains the gate, and a printed JSON re-pin block, saved.
 */
export const perfGate: Recognizer = (log) => {
  const lines: string[] = [];
  const saved: Saved[] = [];
  let heading = '';
  let table = false;
  let bad = 0;
  let repin = false;
  for (let i = 0; i < log.length; i++) {
    const line = log[i] as string;
    if (line.startsWith('### ')) heading = line;
    const row = line.startsWith('|') && line.endsWith('|') ? cells(line) : undefined;
    if (row?.[0] === 'metric' && row.at(-1) === 'verdict') {
      table = true;
      bad = 0;
      continue;
    }
    if (table && row !== undefined) {
      const verdict = row.at(-1) as string;
      if (verdict === 'ok' || /^-+$/.test(verdict)) continue;
      if (bad === 0)
        lines.push(heading, '| metric | baseline | measured | delta | tolerance | verdict |');
      bad += 1;
      repin ||= verdict.includes('re-pin');
      lines.push(line);
      continue;
    }
    if (!table) continue;
    table = false;
    if (bad === 0) continue;
    if (line.trim() !== '' && !line.startsWith('##[')) lines.push(clip(line));
    if (!repin || log[i + 1] !== '{') continue;
    const end = log.indexOf('}', i + 1);
    if (end < 0) continue;
    const content = `${log.slice(i + 1, end + 1).join('\n')}\n`;
    try {
      JSON.parse(content);
    } catch (error) {
      lines.push(`the re-pin block does not parse as JSON: ${(error as Error).message}`);
      continue;
    }
    // Log text is not trusted: the whole field after "against", less the sentence's
    // full stop, must be a plain bench/baselines/ name, or there is no target.
    const field = /against (\S+)/.exec(line)?.[1]?.replace(/[.,:]$/, '');
    const target = field !== undefined && BASELINE.test(field) ? field : undefined;
    saved.push({ name: `repin-${saved.length + 1}.json`, content, ...(target ? { target } : {}) });
    i = end;
  }
  return { lines, saved };
};

export const RECOGNIZERS: Array<[string, Recognizer]> = [
  ['ctest', ctest],
  ['bun test', bunTest],
  ['gate', gate],
  ['compiler / lint', compiler],
  ['perf gate', perfGate],
];

const ANNOTATION = /^##\[error\](.*)/;

/** The last lines before the first `##[error]`, when no recognizer knew the failure. */
export const fallback = (log: string[]) => {
  const first = log.findIndex((line) => ANNOTATION.test(line));
  const before = log.slice(0, first < 0 ? log.length : first).filter((l) => l.trim() !== '');
  return before.slice(-40).map(clip);
};

/** The digest of one job's log: each recognizer that found something, then the errors. */
export function digest(raw: string): { lines: string[]; saved: Saved[] } {
  const log = cleanLog(raw);
  const lines: string[] = [];
  const saved: Saved[] = [];
  for (const [name, recognize] of RECOGNIZERS) {
    const found = recognize(log);
    if (found.lines.length > 0) lines.push(`── ${name}`, ...found.lines);
    saved.push(...(found.saved ?? []));
  }
  if (lines.length === 0) lines.push('── last lines before the error', ...fallback(log));
  const errors = [
    ...new Set(
      log
        .map((line) => ANNOTATION.exec(line)?.[1]?.trim())
        .filter(
          (text): text is string => !!text && !/^Process completed with exit code/.test(text),
        ),
    ),
  ];
  if (errors.length > 0) lines.push('── errors GitHub annotated', ...cap(errors, 10, 0).map(clip));
  return { lines, saved };
}
