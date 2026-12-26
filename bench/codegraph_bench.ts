// From no index to the first answer: ulsp and CodeGraph (docs/engine/compared-with-codegraph.md).
//
//   bun run bench/codegraph_bench.ts <folder of checkouts> --ulsp <ulsp> --codegraph <codegraph> \
//       [--repos gin,okhttp] [--rounds 5] [--json <out.json>]
//
// The checkouts are the ones CodeGraph's own README measures itself on, VS Code aside: see the
// page. Each run gets a fresh copy, a fresh home and no process left from the run before, then
// `<tool> init` and one question, each in its own process. The clock stops at the answer, so an
// index that is still being finished gains nothing. The same question is asked again at the end:
// if the answer changed, the index was not finished and the run is refused. So is a round that
// answers differently from the first one: one answer stands for all of a repository's times.
//
// The tools run one at a time and swap who goes first every round. Neither is held to a number of
// cores: CodeGraph sizes its workers to the machine it finds. CodeGraph's telemetry is off, and it
// writes only into the copy.
import { spawnSync } from 'node:child_process';
import { randomUUID } from 'node:crypto';
import { cpSync, mkdirSync, readdirSync, readFileSync, realpathSync, writeFileSync } from 'node:fs';
import { cpus, loadavg } from 'node:os';
import { join } from 'node:path';

import { cli } from '../scripts/lib/cli.ts';
import { scratchDir } from '../scripts/lib/scratch.ts';
import { median } from '../scripts/qa/lib/stats.ts';
import { markdownTable } from '../scripts/qa/lib/table.ts';
import { codeOnly } from './code_only.ts';
import { type Call, readTypeScript } from './typescript_code.ts';

/** CodeGraph's benchmark table, smallest first, and the language of each. */
export const REPOS = [
  { dir: 'gin', ext: /\.go$/ },
  { dir: 'alamofire', ext: /\.swift$/ },
  { dir: 'excalidraw', ext: /\.tsx?$/ },
  { dir: 'okhttp', ext: /\.(kt|java)$/ },
  { dir: 'tokio', ext: /\.rs$/ },
  { dir: 'django', ext: /\.py$/ },
] as const;
const ARMS = ['ulsp', 'codegraph'] as const;
type Arm = (typeof ARMS)[number];
const TIMEOUT_MS = 10 * 60_000;
/** A function that starts its line and has no receiver. */
const FREE =
  /^(?:(?:pub(?:\([^)]*\))?|public|internal|private|export|default|async|unsafe|const)\s+)*(?:func|function|fun|fn|def)\s+(\w+)\s*[(<]/gm;
/** Any function or method. */
const DEFINED = /\b(?:func|function|fun|fn|def)\s+(?:\([^)]*\)\s*)?(\w+)/g;
/** `fun <K, V> Map<K, V>.merge(`, `fun Box?.put(`: type parameters and the receiver come first. */
const DEFINED_KOTLIN = /\bfun\s+(?:<[^(){}=]*>\s*)?(?:[^(){}=\n]*\.)?(\w+)(?=\s*\()/g;
/** A name used for something else: declared, given a value or a type, or read as a member. */
const ELSE =
  /\b(?:let|var|val|const|static|case)\s+(\w+)|\b(\w+)\??\s*(?::(?!:)|=(?!=))|\.(\w+)\b(?!!?\s*(?:\(|<|::|\?\.\s*[(<]))/g;
/** A name worth asking about. */
const LONG = /^[A-Za-z]\w{5,}$/;
/** A call. Where a line break ends the statement, the parenthesis is on the name's line. */
const CALL = /(\.?)\b([A-Za-z]\w{5,})(?:<[^()]*>)?[ \t]*\(/g;
const CALL_RUST = /(\.?)\b([A-Za-z]\w{5,})\s*(?:::\s*<[^()]*>\s*)?\(/g;

/** A file's code, and every call in it. */
export function readCode(text: string, path: string): { code: string; calls: Call[] } {
  if (/\.tsx?$/.test(path)) return readTypeScript(text, path);
  const code = codeOnly(text, path);
  const found = code.matchAll(path.endsWith('.rs') ? CALL_RUST : CALL);
  const calls = [...found].map(({ 1: dot = '', 2: name = '', index }) => {
    return { name, at: index + dot.length, dot: dot !== '' };
  });
  return { code, calls };
}
/** A question whose list of files a reader can still check by eye. */
const MOST_FILES = 20;

/** Who goes first this round: they swap. */
export const order = (round: number): Arm[] => (round % 2 ? [...ARMS] : [...ARMS].reverse());

/** A function to ask about, the file it is defined in, and those that call it. */
export interface Question {
  name: string;
  home: string;
  files: string[];
  /** Outside any class, and nowhere called as `x.name()`. */
  free: boolean;
}

/**
 * The functions a text search can answer for: defined exactly once, with a name of more than one
 * word that names nothing else. `files` is what the text search says calls it. A function outside
 * any class that is nowhere called as `x.name()` is `free` (Go and Python write a module's function
 * that way too, and are not asked): a library type may share a method's name, and a text search
 * cannot tell those calls apart.
 */
export function askable(sources: ReadonlyMap<string, string>): Question[] {
  const defined = new Map<string, string[]>();
  const called = new Map<string, Set<string>>();
  const taken = new Set<string>();
  const free = new Set<string>();
  const member = new Set<string>();
  for (const [path, text] of sources) {
    const { code, calls } = readCode(text, path);
    const names = new Set<number>();
    for (const m of code.matchAll(path.endsWith('.kt') ? DEFINED_KOTLIN : DEFINED)) {
      const name = m[1] ?? '';
      defined.set(name, [...(defined.get(name) ?? []), path]);
      names.add(m.index + m[0].length - name.length);
    }
    for (const [, name = ''] of code.matchAll(FREE)) free.add(name);
    const calledAt = new Set(calls.map(({ at }) => at));
    const rest = code.replace(/^\s*import\b.*$/gm, (line) => ' '.repeat(line.length));
    for (const { 1: a, 2: b, 3: read, index } of rest.matchAll(ELSE))
      if (!read || !calledAt.has(index + 1)) taken.add(a ?? b ?? read ?? '');
    for (const { name, at, dot } of calls) {
      if (names.has(at) || !LONG.test(name)) continue;
      called.set(name, (called.get(name) ?? new Set()).add(path));
      if (dot && !/\.(go|py)$/.test(path)) member.add(name);
    }
  }
  return [...called]
    .filter(([name]) => defined.get(name)?.length === 1 && !taken.has(name))
    .filter(([name]) => /[a-z][A-Z]|[a-z]_[a-z]/.test(name))
    .map(([name, files]) => ({
      ...{ name, home: defined.get(name)?.[0] ?? '', files: [...files].sort() },
      free: free.has(name) && !member.has(name),
    }));
}

/** Called from more files first, then by name. */
export const mostCalled = (a: Question, b: Question) =>
  b.files.length - a.files.length || (a.name < b.name ? -1 : 1);

/**
 * The question for a repository, by rule: of the `askable` functions, the one called from the most
 * files, 20 at most, first by name on a tie. A free function comes before a method.
 */
export function pickQuestion(sources: ReadonlyMap<string, string>) {
  const [best] = askable(sources)
    .filter(({ files }) => files.length <= MOST_FILES)
    .sort((a, b) => Number(b.free) - Number(a.free) || mostCalled(a, b));
  if (!best) throw new Error('no function fits the rule');
  return { name: best.name, files: best.files };
}

/**
 * The files an answer names, and which of them for a proven use. ulsp says which uses it proved
 * and is asked for the rest too (`--allow-heuristic`); CodeGraph lists its own without a label.
 * A cut or an unfinished answer is refused.
 */
export function filesOf(arm: Arm, json: string): { files: string[]; proven?: string[] } {
  const answer = JSON.parse(json);
  if (arm === 'codegraph') {
    if (answer.truncated) throw new Error('codegraph: the answer was cut');
    return { files: unique(answer.callers.map((c: { filePath: string }) => c.filePath)) };
  }
  const { index, incoming, truncated } = answer.data;
  if (truncated || index.pending_files > 0) throw new Error('ulsp: the answer is not whole');
  const paths = (uses: { path: string }[]) => unique(uses.map((use) => use.path));
  const proven = incoming.filter((use: { provenance: string }) => use.provenance === 'resolved');
  return { files: paths(incoming), proven: paths(proven) };
}
const same = (a: string[], b: string[]) => JSON.stringify(a) === JSON.stringify(b);
const unique = (paths: string[]) => [...new Set(paths)].sort();

/** What each says it indexed: files, and symbols (CodeGraph's nodes also count files and imports). */
export function indexed(arm: Arm, text: string): { files: number; symbols: number } {
  const number = (re: RegExp) => Number((re.exec(text)?.[1] ?? '0').replaceAll(',', ''));
  const got =
    arm === 'ulsp'
      ? { files: number(/indexed ([\d,]+) files/), symbols: number(/files, ([\d,]+) symbols/) }
      : { files: number(/Indexed ([\d,]+) files/), symbols: number(/([\d,]+) nodes/) };
  if (!got.files || !got.symbols || /\b(failed|error)/i.test(text))
    throw new Error(`${arm} did not index everything: ${text}`);
  return got;
}

/** Stops what one run left behind. `mark` is that run's alone, so another bench is never touched. */
function killAll(mark: string) {
  const running = () =>
    readdirSync('/proc').filter((pid) => {
      try {
        return (
          /^\d+$/.test(pid) &&
          readFileSync(`/proc/${pid}/environ`, 'utf8').split('\0').includes(`BENCH_RUN=${mark}`)
        );
      } catch {
        return false; // gone, or another user's
      }
    });
  const first = running().length;
  for (let pids = running(); pids.length > 0; pids = running()) {
    for (const pid of pids)
      try {
        process.kill(Number(pid), 'SIGKILL');
      } catch {} // it went by itself
    Bun.sleepSync(20);
  }
  return first;
}

interface Sample extends ReturnType<typeof indexed> {
  repo: string;
  round: number;
  arm: Arm;
  initMs: number;
  /** From the `init` command to the first answer. */
  readyMs: number;
  answer: ReturnType<typeof filesOf>;
  /** How many files ulsp lists when it is not asked for its unproven uses. Not timed. */
  byDefault?: number;
  /** Processes the tool left running, which were stopped. */
  left: number;
  load: number;
}

/**
 * One repository's row: each tool's times, and its answer beside the files a text search names.
 * One answer stands for all the times, so a round that answers differently is refused. How many
 * times sooner ulsp answered is given only where both answers are whole.
 */
export function compare(truth: string[], samples: Sample[]) {
  const of = (arm: Arm) => {
    const runs = samples.filter((s) => s.arm === arm);
    const [first] = runs;
    if (!first) throw new Error(`${arm}: no run`);
    const answer = first.answer.files;
    const other = runs.findIndex((s) => !same(s.answer.files, answer));
    if (other > 0) throw new Error(`${arm}: round ${other + 1} did not answer as round 1 did`);
    const ready = runs.map((s) => s.readyMs);
    return {
      ms: median(ready),
      spread: [Math.min(...ready), Math.max(...ready)],
      files: first.files,
      symbols: first.symbols,
      found: truth.filter((f) => answer.includes(f)).length,
      missed: truth.filter((f) => !answer.includes(f)),
      extra: answer.filter((f) => !truth.includes(f)),
      proven: first.answer.proven?.length,
      byDefault: first.byDefault,
    };
  };
  const [ulsp, codegraph] = [of('ulsp'), of('codegraph')];
  const whole = [ulsp, codegraph].every((a) => a.missed.length === 0);
  return { ulsp, codegraph, times: whole ? codegraph.ms / ulsp.ms : undefined };
}

if (import.meta.main) {
  const { args, values } = cli({
    usage:
      'bun run bench/codegraph_bench.ts <folder of checkouts> --ulsp <ulsp> ' +
      '--codegraph <codegraph> [--repos gin,okhttp] [--rounds 5] [--json <out.json>]',
    about: 'Times ulsp and CodeGraph from no index to the first answer.',
    valued: ['--ulsp', '--codegraph', '--repos', '--rounds', '--json'],
    args: [1, 1],
  });
  const bin = { ulsp: values['--ulsp'] ?? 'ulsp', codegraph: values['--codegraph'] ?? 'codegraph' };
  const rounds = Number(values['--rounds'] ?? 5);
  const wanted = values['--repos']?.split(',');
  const repos = REPOS.filter((r) => !wanted || wanted.includes(r.dir));

  const run = (arm: Arm, mark: string, cwd: string, home: string, argv: string[]) => {
    const started = performance.now();
    const r = spawnSync(bin[arm], argv, {
      cwd,
      env: {
        PATH: process.env['PATH'] ?? '',
        HOME: home,
        XDG_RUNTIME_DIR: join(home, 'run'),
        LANG: 'C.UTF-8',
        BENCH_RUN: mark,
        DO_NOT_TRACK: '1',
        CODEGRAPH_TELEMETRY: '0',
        CODEGRAPH_NO_UPDATE_CHECK: '1',
      },
      encoding: 'utf8',
      timeout: TIMEOUT_MS,
      maxBuffer: 1 << 28,
    });
    const ms = performance.now() - started;
    if (r.status !== 0) throw new Error(`${arm} ${argv.join(' ')}: ${r.stderr || r.stdout}`);
    return { ms, out: r.stdout, all: `${r.stdout}${r.stderr}` };
  };

  const started = new Date().toISOString();
  const samples: Sample[] = [];
  const rows = [];
  for (const { dir, ext } of repos) {
    const from = realpathSync(join(args[0] ?? '', dir));
    const git = (...argv: string[]) =>
      spawnSync('git', ['-C', from, ...argv], { encoding: 'utf8', maxBuffer: 1 << 26 }).stdout;
    const paths = git('ls-files')
      .split('\n')
      .filter((p) => ext.test(p));
    const question = pickQuestion(
      new Map(paths.map((p) => [p, readFileSync(join(from, p), 'utf8')])),
    );
    const commit = git('rev-parse', 'HEAD').trim();
    for (let round = 1; round <= rounds; round++) {
      for (const arm of order(round)) {
        using scratch = scratchDir('codegraph-bench-');
        const [copy, home] = [join(scratch.dir, dir), join(scratch.dir, 'home')];
        mkdirSync(join(home, 'run'), { recursive: true, mode: 0o700 });
        cpSync(from, copy, {
          recursive: true,
          filter: (src) => !/\/\.(codegraph|ulsp|serena)$/.test(src),
        });
        const mark = randomUUID();
        const load = loadavg()[0] ?? 0;
        const ask =
          arm === 'ulsp'
            ? ['relations', question.name, '--allow-heuristic', '--limit', '1000', '--json']
            : ['callers', question.name, '--limit', '1000', '--json'];
        const init = run(arm, mark, copy, home, arm === 'ulsp' ? ['init'] : ['init', '--yes']);
        const first = run(arm, mark, copy, home, ask);
        const answer = filesOf(arm, first.out);
        Bun.sleepSync(500);
        const again = filesOf(arm, run(arm, mark, copy, home, ask).out);
        if (!same(again.files, answer.files))
          throw new Error(`${arm} on ${dir}: the first answer was not the last one`);
        const plain = ask.filter((a) => a !== '--allow-heuristic');
        const byDefault =
          arm === 'ulsp'
            ? filesOf(arm, run(arm, mark, copy, home, plain).out).files.length
            : undefined;
        samples.push({
          ...(byDefault === undefined ? {} : { byDefault }),
          ...{ repo: dir, round, arm, initMs: init.ms, readyMs: init.ms + first.ms, answer },
          ...{ ...indexed(arm, init.all), left: killAll(mark), load },
        });
        console.error(`${dir} ${round} ${arm} ${((init.ms + first.ms) / 1000).toFixed(2)} s`);
      }
    }
    const runs = samples.filter((s) => s.repo === dir);
    rows.push({ repo: dir, commit, ...question, ...compare(question.files, runs) });
  }

  if (values['--json']) {
    const version = (arm: Arm) =>
      /\d+\.\d+\.\d+/.exec(spawnSync(bin[arm], ['--version'], { encoding: 'utf8' }).stdout)?.[0];
    const versions = { ulsp: version('ulsp'), codegraph: version('codegraph') };
    const machine = { cpus: cpus().length, model: cpus()[0]?.model };
    const report = {
      started,
      date: new Date().toISOString(),
      rounds,
      versions,
      machine,
      rows,
      samples,
    };
    writeFileSync(values['--json'], `${JSON.stringify(report, null, 1)}\n`);
  }
  const sec = (ms: number) => `${(ms / 1000).toFixed(2)} s`;
  console.log(
    markdownTable(
      ['Repository', 'Question', 'ulsp', 'CodeGraph', 'Times', 'ulsp found', 'CodeGraph found'],
      rows.map((r) => [
        ...[
          r.repo,
          r.name,
          sec(r.ulsp.ms),
          sec(r.codegraph.ms),
          r.times?.toFixed(1) ?? 'not claimed',
        ],
        ...[r.ulsp, r.codegraph].map((a) => `${a.found} of ${r.files.length} +${a.extra.length}`),
      ]),
    ),
  );
}
