// Offline agent evals (plan 101 slice 21; docs/engine/evals.md): tool calls, tokens and
// answer correctness per task, for a scripted grep+read agent vs one `ulsp explore`
// (vs one `codegraph explore` with --codegraph), plus the Claude Code hook's latency.
// No model is called, nothing leaves the machine (unless --codegraph: that arm runs a
// third-party binary), and the target repo is only ever read: its tracked files are
// copied into a scratch dir and indexed there with a scratch XDG_CACHE_HOME.
//
//   bun run bench/evals/run.ts [--tasks <file.json>]... [--repo <dir>] [--read-files 5]
//       [--hook-runs 5] [--codegraph] [--json]
//
// Default task set: bench/evals/tasks/self.json (this repo). A set over a pinned corpus
// repo names it `name@commit` (`bin/qa corpus fetch <name>` first); one for another
// checkout names it in `repo` (relative to the main checkout's parent) or takes --repo;
// sets that quote private code stay out of this tree. ULSP_BIN picks the binary
// (default build/dev/ulsp; numbers in the docs come from a release build).
// The model-in-the-loop evals are `bin/qa evals` (scripts/qa/evals/run.ts).
import {
  closeSync,
  openSync,
  readFileSync,
  readSync,
  realpathSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { join, resolve } from 'node:path';

import { has } from '../../scripts/lib/cmd.ts';
import { resolveTarget } from '../../scripts/qa/corpus.ts';
import {
  type ArmResult,
  answerKeyPaths,
  type EvalTask,
  exploreFailure,
  filesToRead,
  grepEvent,
  missingFacts,
  parseRgCount,
  readLines,
  readView,
  repoRelative,
  rgFailure,
  summarize,
  type TaskSet,
  validateTaskSet,
} from '../../scripts/qa/evals/offline.ts';
import { intFlag, parseArgs } from '../../scripts/qa/lib/args.ts';
import {
  mainCheckoutRoot,
  REPO_ROOT,
  reportDir,
  Scratch,
  ulspBin,
} from '../../scripts/qa/lib/paths.ts';
import { timed } from '../../scripts/qa/lib/proc.ts';
import { percentile, QaError } from '../../scripts/qa/lib/stats.ts';
import { markdownTable, ms } from '../../scripts/qa/lib/table.ts';
import { snapshotTree } from '../../scripts/qa/lib/workspace.ts';

const CALL_TIMEOUT_MS = 10 * 60_000;

interface SetRun {
  set: string;
  files: number;
  initMs: number;
  codegraphInitMs: number | null;
  results: ArmResult[];
  hookMs: number[];
  hookHints: number;
}

async function runSet(
  taskSet: TaskSet,
  repoRoot: string,
  opts: { readFiles: number; hookRuns: number; codegraph: boolean },
  taskFiles: string[],
): Promise<SetRun> {
  using scratch = new Scratch(`evals-offline-${taskSet.name}`);
  const copy = await snapshotTree(repoRoot, join(scratch.dir, 'repo'));
  const root = copy.root;
  // Every task file of this run, not only this set's: two sets can share a fact.
  // Lexical and physical paths both: a task file may be reached through a symlink.
  const roots = [resolve(repoRoot), realpathSync(repoRoot)];
  const keys = [...taskFiles, ...taskFiles.map((f) => realpathSync(f))];
  const answerKey = answerKeyPaths(
    copy.files,
    roots.flatMap((r) => repoRelative(r, keys)),
  );
  for (const f of answerKey) rmSync(join(root, f));
  const env = { XDG_CACHE_HOME: scratch.cacheHome };
  const bin = ulspBin();
  const init = await timed([bin, 'init', '--no-marker', root], {
    env,
    scratch: scratch.dir,
    timeoutMs: CALL_TIMEOUT_MS,
  });
  if (init.code !== 0) throw new QaError(`ulsp init failed (${init.code}): ${init.stderr}`);
  let codegraphInitMs: number | null = null;
  const codegraph = opts.codegraph && (await has('codegraph'));
  if (codegraph) {
    const cg = await timed(['codegraph', 'init', '-y', root], {
      scratch: scratch.dir,
      timeoutMs: CALL_TIMEOUT_MS,
    });
    if (cg.code !== 0) throw new QaError(`codegraph init failed (${cg.code}): ${cg.stderr}`);
    codegraphInitMs = cg.ms;
  }
  const run: SetRun = {
    set: taskSet.name,
    files: copy.files.length - answerKey.length,
    initMs: init.ms,
    codegraphInitMs,
    results: [],
    hookMs: [],
    hookHints: 0,
  };
  for (const task of taskSet.tasks) {
    run.results.push(await grepRead(taskSet.name, task, root, scratch.dir, opts.readFiles));
    run.results.push(
      await oneCall(taskSet.name, task, 'ulsp', [bin, 'explore', '--root', root, ...words(task)], {
        env,
        scratch: scratch.dir,
      }),
    );
    if (codegraph) {
      run.results.push(
        await oneCall(
          taskSet.name,
          task,
          'codegraph',
          ['codegraph', 'explore', '-p', root, task.query],
          {
            scratch: scratch.dir,
          },
        ),
      );
    } else {
      run.results.push({
        set: taskSet.name,
        task: task.id,
        arm: 'codegraph',
        calls: 0,
        output: '',
        wallMs: 0,
        missing: [],
        skipped: opts.codegraph ? 'codegraph not installed' : 'not requested (--codegraph)',
      });
    }
    for (let i = 0; i < opts.hookRuns; i++) {
      const h = await timed([bin, 'hook', 'pre-tool-use'], {
        env,
        stdin: grepEvent(task.grep, root),
        scratch: scratch.dir,
        timeoutMs: CALL_TIMEOUT_MS,
      });
      if (h.code !== 0) throw new QaError(`the hook exited ${h.code}: it must always exit 0`);
      run.hookMs.push(h.ms);
      if (i === 0 && h.stdout.trim()) run.hookHints++;
    }
  }
  return run;
}

const words = (t: EvalTask) => t.query.split(/\s+/).filter(Boolean);

/** The part of a file a Read can show, streamed: never the whole of a huge one. */
function readPrefix(path: string): string {
  const fd = openSync(path, 'r');
  try {
    const buf = Buffer.alloc(64 * 1024);
    const decoder = new TextDecoder();
    function* chunks(): Generator<string> {
      for (let n = readSync(fd, buf); n > 0; n = readSync(fd, buf)) {
        yield decoder.decode(buf.subarray(0, n), { stream: true });
      }
    }
    return readLines(chunks());
  } finally {
    closeSync(fd);
  }
}

async function grepRead(
  set: string,
  task: EvalTask,
  root: string,
  scratch: string,
  readFiles: number,
): Promise<ArmResult> {
  const started = performance.now();
  const list = await timed(
    ['rg', '--no-config', '--count', '--null', '--no-messages', '-e', task.grep, '.'],
    {
      cwd: root,
      scratch,
      timeoutMs: CALL_TIMEOUT_MS,
    },
  );
  const failed = rgFailure(list.code, list.stderr, task.grep);
  if (failed) throw new QaError(`grep-read ${task.id}: ${failed}`);
  const rows = parseRgCount(list.stdout);
  const files = filesToRead(rows, readFiles);
  // The Grep result an agent sees (files_with_matches), then one Read per file.
  let output = rows.map((r) => `${r.path}\n`).join('');
  for (const f of files) output += readView(f, readPrefix(join(root, f)));
  return {
    set,
    task: task.id,
    arm: 'grep-read',
    calls: 1 + files.length,
    output,
    wallMs: performance.now() - started,
    missing: missingFacts(output, task.expect),
  };
}

async function oneCall(
  set: string,
  task: EvalTask,
  arm: 'ulsp' | 'codegraph',
  argv: string[],
  o: { env?: Record<string, string>; scratch: string },
): Promise<ArmResult> {
  const t = await timed(argv, { ...o, timeoutMs: CALL_TIMEOUT_MS });
  if (t.timedOut || t.signal) throw new QaError(`${arm} ${task.id}: ${t.signal ?? 'timed out'}`);
  const failed = exploreFailure(arm, t.code, t.stderr);
  if (failed) throw new QaError(`${task.id}: ${failed}`);
  return {
    set,
    task: task.id,
    arm,
    calls: 1,
    output: t.stdout,
    wallMs: t.ms,
    missing: missingFacts(t.stdout, task.expect),
  };
}

/** `self`, a pinned corpus repo (`chi@0a20a0e3400e`), or a path beside the main checkout. */
async function repoOf(spec: string): Promise<string> {
  if (spec === 'self') return REPO_ROOT;
  const [name, commit] = spec.split('@');
  if (!name || !commit) return resolve(await mainCheckoutRoot(), '..', spec);
  const target = await resolveTarget(name);
  if (!target.revision?.startsWith(commit)) {
    throw new QaError(`${spec}: the corpus pins ${name} at ${target.revision}; repin the task set`);
  }
  return target.root;
}

async function main(argv: string[]): Promise<number> {
  const p = parseArgs(
    argv,
    ['--tasks', '--repo', '--read-files', '--hook-runs'],
    ['--codegraph', '--json'],
  );
  const taskFiles = argv.flatMap((a, i) => (argv[i - 1] === '--tasks' ? [resolve(a)] : []));
  if (taskFiles.length === 0) taskFiles.push(join(REPO_ROOT, 'bench/evals/tasks/self.json'));
  if (!(await has('rg'))) throw new QaError('the grep-read arm needs ripgrep (`rg`) on PATH');
  const opts = {
    readFiles: intFlag(p, '--read-files', 5),
    hookRuns: intFlag(p, '--hook-runs', 5),
    codegraph: p.switches.has('--codegraph'),
  };
  const runs: SetRun[] = [];
  for (const file of taskFiles) {
    const set = JSON.parse(readFileSync(file, 'utf8')) as TaskSet;
    const errors = validateTaskSet(set);
    if (errors.length) throw new QaError(`${file}:\n  ${errors.join('\n  ')}`);
    const repo = p.values['--repo'] ?? (await repoOf(set.repo));
    runs.push(await runSet(set, repo, opts, taskFiles));
  }
  const results = runs.flatMap((r) => r.results);
  const out = join(reportDir(new Date()), 'evals-offline.json');
  writeFileSync(out, `${JSON.stringify({ opts, runs }, null, 2)}\n`);
  if (p.switches.has('--json')) {
    console.log(
      JSON.stringify({ runs: runs.map(({ results: _, ...r }) => r), summary: summarize(results) }),
    );
    return 0;
  }
  for (const r of runs) {
    console.log(
      `\n## ${r.set} — ${r.files} files, ulsp init ${ms(r.initMs)}` +
        (r.codegraphInitMs === null ? '' : `, codegraph init ${ms(r.codegraphInitMs)}`),
    );
    console.log(
      markdownTable(
        [
          'arm',
          'answered',
          'calls / task',
          'tokens / task (median)',
          'tokens / answer',
          'wall / task (median)',
        ],
        summarize(r.results).map((s) => [
          s.arm,
          `${s.answered}/${s.tasks}`,
          s.meanCalls,
          s.medianTokens,
          s.tokensPerAnswer,
          ms(s.medianWallMs),
        ]),
      ),
    );
    if (r.hookMs.length) {
      console.log(
        `hook: p50 ${ms(percentile(r.hookMs, 50))} · p99 ${ms(percentile(r.hookMs, 99))} · ` +
          `hint on ${r.hookHints}/${r.results.length / 3} greps`,
      );
    }
    for (const x of r.results.filter((x) => !x.skipped && x.missing.length)) {
      console.log(
        `  ${x.arm} ${x.task}: missing ${x.missing.map((m) => JSON.stringify(m)).join(', ')}`,
      );
    }
  }
  console.log(`\nrecords: ${out}`);
  return 0;
}

try {
  process.exit(await main(process.argv.slice(2)));
} catch (e) {
  console.error(`evals: ${e instanceof Error ? e.message : String(e)}`);
  process.exit(e instanceof QaError ? 2 : 1);
}
