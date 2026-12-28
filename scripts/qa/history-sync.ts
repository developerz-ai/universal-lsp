/** Replay a fast-forward in isolated batch CLI caches. Corpus files are data, never commands. */
import { existsSync, mkdirSync, realpathSync } from 'node:fs';
import { isAbsolute, join, relative, resolve, sep } from 'node:path';

import { run } from '../lib/cmd.ts';
import { fail, step } from '../lib/log.ts';
import { missingFacts, tokens } from './evals/offline.ts';
import { parseArgs } from './lib/args.ts';
import { REPO_ROOT, reportDir, Scratch, ulspBin, writeReport } from './lib/paths.ts';
import { type Timed, timed } from './lib/proc.ts';
import { percentile, QaError } from './lib/stats.ts';
import { argvFor, at, classify, type Envelope, parseEnvelope } from './lib/ulsp.ts';

export const HISTORY_LIST = 'tests/corpus/history-sync.json';
const SHA = /^[0-9a-f]{40}$/;
const REMOTE = /^https:\/\/github\.com\/[\w-]+\/[\w.-]+$/;
const FALLBACK = 'cached resolutions unusable, re-resolving every file:';
const INDEX_MS = 15 * 60_000;
const QUERY_MS = 90_000;
const SAMPLES = 10;

export interface HistoryCase {
  name: string;
  url: string;
  old: string;
  target: string;
  baselineFallback: boolean;
  deltaFiles: number;
  maxResolved: number;
  maxRepublished: number;
  minReused: number;
  sentinel: { path: string; symbol: string };
  symbol: string;
  file: string;
  question: string;
  exploreEvidence: string[];
}

const text = (v: unknown): v is string => typeof v === 'string' && v.trim().length > 0;
const operand = (v: unknown): v is string => text(v) && !v.startsWith('-') && !v.includes('\0');
const path = (v: unknown): v is string =>
  operand(v) &&
  !v.includes('\\') &&
  !v.includes(':') &&
  v.split('/').every((p) => p && p !== '..' && p !== '.');
const count = (v: unknown): v is number =>
  typeof v === 'number' && Number.isSafeInteger(v) && v >= 0;

export function parseCases(json: unknown): HistoryCase[] {
  const cases = at(json, 'cases');
  if (!Array.isArray(cases) || cases.length === 0) throw new QaError(`${HISTORY_LIST}: no cases`);
  const seen = new Set<string>();
  return cases.map((value: unknown) => {
    const name = at(value, 'name');
    const error = (why: string) => new QaError(`${HISTORY_LIST}: ${String(name)}: ${why}`);
    if (!text(name) || !/^[a-z][a-z0-9-]*$/.test(name) || seen.has(name))
      throw error('expected a unique case name');
    seen.add(name);
    const url = at(value, 'url');
    const old = at(value, 'old');
    const target = at(value, 'target');
    if (!text(url) || !REMOTE.test(url) || /\/\.{1,2}$/.test(url))
      throw error('expected a public GitHub HTTPS remote');
    if (!text(old) || !text(target) || !SHA.test(old) || !SHA.test(target) || old === target)
      throw error('expected distinct full old and target commit SHAs');
    const baselineFallback = at(value, 'baselineFallback');
    const deltaFiles = at(value, 'deltaFiles');
    const maxResolved = at(value, 'maxResolved');
    const maxRepublished = at(value, 'maxRepublished');
    const minReused = at(value, 'minReused');
    if (
      typeof baselineFallback !== 'boolean' ||
      !count(deltaFiles) ||
      deltaFiles === 0 ||
      !count(maxResolved) ||
      !count(maxRepublished) ||
      !count(minReused) ||
      (baselineFallback && minReused === 0)
    )
      throw error('expected delta and work bounds, with positive reuse for a reproducer');
    const sentinel = {
      path: at(value, 'sentinel', 'path'),
      symbol: at(value, 'sentinel', 'symbol'),
    };
    const symbol = at(value, 'symbol');
    const file = at(value, 'file');
    const question = at(value, 'question');
    const exploreEvidence = at(value, 'exploreEvidence');
    if (
      !path(sentinel.path) ||
      !operand(sentinel.symbol) ||
      !operand(symbol) ||
      !path(file) ||
      !operand(question) ||
      !Array.isArray(exploreEvidence) ||
      exploreEvidence.length === 0 ||
      !exploreEvidence.every(text)
    )
      throw error('expected a sentinel, query inputs, and required explore evidence');
    return {
      name,
      url,
      old,
      target,
      baselineFallback,
      deltaFiles,
      maxResolved,
      maxRepublished,
      minReused,
      sentinel: { path: sentinel.path, symbol: sentinel.symbol },
      symbol,
      file,
      question,
      exploreEvidence,
    };
  });
}

export function parseDelta(raw: string): { status: string; paths: string[] }[] {
  if (!raw) return [];
  const fields = raw.split('\0');
  if (fields.pop() !== '') throw new QaError('unterminated git delta');
  const delta = [];
  for (let i = 0; i < fields.length; ) {
    const status = fields[i++] ?? '';
    const size = /^[RC]/.test(status) ? 2 : 1;
    const paths = fields.slice(i, i + size);
    if (!/^(?:[ADMT]|[RC]\d{1,3})$/.test(status) || paths.length !== size || paths.some((p) => !p))
      throw new QaError(`invalid git delta entry ${status}`);
    delta.push({ status, paths });
    i += size;
  }
  return delta;
}

export function syncWork(data: Record<string, unknown> | undefined, stderr: string) {
  const value = (key: string) => {
    const field = data?.[key];
    return count(field) ? field : null;
  };
  const diagnostic = [stderr, ...(Array.isArray(data?.problems) ? data.problems.filter(text) : [])]
    .flatMap((s) => s.split('\n'))
    .find((line) => line.startsWith(FALLBACK) || line.startsWith(`note: ${FALLBACK}`));
  return {
    elapsed_ms: value('elapsed_ms'),
    checkpoint_bytes: value('checkpoint_bytes'),
    changed: value('changed'),
    parsed: value('parsed'),
    extractionReused: value('reused'),
    resolved: value('files_resolved'),
    reused: value('resolutions_reused'),
    republished: value('files_republished'),
    restored: typeof data?.restored === 'boolean' ? data.restored : null,
    materialized: typeof data?.materialized === 'boolean' ? data.materialized : null,
    fallback: (text(data?.resolution_fallback) ? data.resolution_fallback : diagnostic) ?? null,
  };
}

interface Runner {
  git(args: string[], cwd: string): Promise<string>;
  engine: typeof timed;
}

const runner: Runner = {
  async git(args, cwd) {
    // Replacing the environment means no user filters, hooks, URL rewrites, or credentials.
    const result = await run(
      [
        'git',
        ...[
          'core.hooksPath=/dev/null',
          'submodule.recurse=false',
          'protocol.allow=never',
          'protocol.https.allow=always',
          'http.followRedirects=false',
          'http.lowSpeedLimit=1',
          'http.lowSpeedTime=60',
        ].flatMap((option) => ['-c', option]),
        ...args,
      ],
      cwd,
      {
        PATH: process.env.PATH,
        SystemRoot: process.env.SystemRoot,
        HOME: cwd,
        XDG_CONFIG_HOME: cwd,
        GIT_CONFIG_NOSYSTEM: '1',
        GIT_CONFIG_GLOBAL: '/dev/null',
        GIT_TERMINAL_PROMPT: '0',
      },
    );
    if (result.code !== 0)
      throw new QaError(`git ${args.join(' ')}: exit ${result.code}: ${result.stderr.trim()}`);
    return result.stdout;
  },
  engine: timed,
};

function canonical(value: unknown): unknown {
  if (Array.isArray(value)) return value.map(canonical);
  if (value === null || typeof value !== 'object') return value;
  return Object.fromEntries(
    Object.keys(value)
      .sort()
      .map((key) => [key, canonical(at(value, key))]),
  );
}

function normalize({ data, next, ...frame }: Envelope, verb: string, root: string) {
  const transient = new Set(['root', 'cache_dir', 'epoch', 'load']);
  const index = Object.fromEntries(
    Object.entries(data.index ?? {}).filter(([key]) => !transient.has(key)),
  );
  const quoted = `'${root.replaceAll("'", "'\\''")}'`;
  const rootFlag = new RegExp(` --root=(?:${RegExp.escape(quoted)}|${RegExp.escape(root)})(?= |$)`);
  const nextCall = (s: string) => s.replace(rootFlag, ' --root=<tree>');
  const answer: Record<string, unknown> = { ...data, index };
  if (verb === 'explore' && text(answer.text)) {
    const lines = answer.text.split('\n');
    // Only the index frame header, not an epoch printed inside a source excerpt.
    lines[2] = (lines[2] ?? '').replace(/^index: epoch \d+(?= · pending )/, 'index: epoch <epoch>');
    if (lines[3] === `root: ${root}`) lines[3] = 'root: <tree>';
    for (let i = lines.length - 2; lines[i]?.startsWith('next: '); i--) {
      const call = lines[i]?.slice(6) ?? '';
      if (next.includes(call)) lines[i] = `next: ${nextCall(call)}`;
    }
    answer.text = lines.join('\n');
  }
  return canonical({ ...frame, data: answer, next: next.map(nextCall) });
}

const queries = (p: HistoryCase) => [
  { name: 'sentinel', args: ['relations', p.sentinel.symbol, '--limit', '50'] },
  { name: 'relations', args: ['relations', p.symbol, '--limit', '50'] },
  { name: 'explore', args: ['explore', p.question, '--budget', '12000', '--max-files', '3'] },
  { name: 'impact', args: ['impact', p.symbol, '--depth', '3', '--limit', '200'] },
  { name: 'affected', args: ['affected', p.file] },
];

const dist = (values: number[]) => ({ p50: percentile(values, 50), p95: percentile(values, 95) });

function measure(samples: Timed[], evidence: string[]) {
  const usable = samples.every((s) => s.code === 0 && !s.timedOut && !s.signal && s.stdout.trim());
  return {
    sampleCount: samples.length,
    estimator: 'ceil(UTF-8 bytes / 3.6)',
    process_elapsed_ms: usable ? dist(samples.map((s) => s.ms)) : null,
    bytes: usable ? dist(samples.map((s) => Buffer.byteLength(s.stdout, 'utf8'))) : null,
    estimatedTokens: usable ? dist(samples.map((s) => tokens(s.stdout))) : null,
    samples: samples.map(({ ms, code, stderr, signal, timedOut, stdout }) => ({
      ms,
      code,
      stderr,
      signal,
      timedOut,
      missingEvidence: missingFacts(stdout, evidence),
    })),
  };
}

export async function replayHistory(p: HistoryCase, candidate: string, base?: string, io = runner) {
  using history = new Scratch(`history-${p.name}`);
  const git = (args: string[]) => io.git(args, history.dir);
  const failures: string[] = [];
  await git(['init', '--bare', '--quiet', '--template=']);
  await git(['fetch', '--no-tags', '--no-recurse-submodules', p.url, p.target]);
  await git(['merge-base', '--is-ancestor', p.old, p.target]);
  const delta = parseDelta(
    await git(['diff', '--name-status', '-z', '--find-renames', p.old, p.target, '--']),
  );
  if (delta.length !== p.deltaFiles)
    failures.push(`git delta: expected ${p.deltaFiles}, got ${delta.length}`);
  if (delta.some(({ paths }) => paths.includes(p.sentinel.path))) failures.push('sentinel changed');

  async function arm(label: string, binary: string, warm: boolean, legacy = false) {
    using scratch = new Scratch(`history-${label}`);
    const root = join(realpathSync(scratch.dir), 'tree');
    const home = join(realpathSync(scratch.dir), 'home');
    mkdirSync(home);
    const cache = process.platform === 'win32' ? home : realpathSync(scratch.cacheHome);
    const env = {
      HOME: home,
      USERPROFILE: home,
      LOCALAPPDATA: home,
      XDG_CONFIG_HOME: home,
      XDG_STATE_HOME: home,
      XDG_CACHE_HOME: cache,
      ULSP_NO_UPDATE_CHECK: '1',
    };
    const engine = (args: string[], timeoutMs = QUERY_MS) =>
      io.engine([binary, ...args], { cwd: root, env, scratch: scratch.dir, timeoutMs });
    const checkout = async (commit: string, first: boolean) => {
      await git(
        first
          ? ['worktree', 'add', '--detach', root, commit]
          : ['-C', root, 'checkout', '--detach', commit],
      );
      const actual = (await git(['-C', root, 'rev-parse', '--verify', 'HEAD'])).trim();
      if (actual !== commit)
        throw new QaError(`${label}: ${root} at ${actual}, expected ${commit}`);
    };
    const ask = async (verb: string, args: string[], lifecycle = false) => {
      const [, ...argv] = argvFor({ bin: binary, root }, verb, args);
      const result = await engine(argv, lifecycle ? INDEX_MS : QUERY_MS);
      const envelope = parseEnvelope(result.stdout);
      const problem = classify(result, envelope, verb === 'affected' ? ['ok', 'false'] : ['ok']);
      const call = `${label} ${[verb, ...args].join(' ')}`;
      if (problem) failures.push(`${call}: ${problem}`);
      const data = envelope?.data;
      const index = at(data, 'index');
      const reportedRoot = at(index, 'root');
      if (
        !text(reportedRoot) ||
        resolve(reportedRoot) !== root ||
        at(index, 'reconciled') !== true ||
        at(index, 'pending_files') !== 0
      )
        failures.push(`${call}: not a settled index of the pinned tree`);
      const dir = at(index, 'cache_dir');
      const inside = text(dir) && isAbsolute(dir) ? relative(cache, dir) : '..';
      if (!inside || isAbsolute(inside) || inside === '..' || inside.startsWith(`..${sep}`))
        failures.push(`${call}: index cache outside its scratch home`);
      if (!Array.isArray(envelope?.next) || !envelope.next.every(text))
        failures.push(`${call}: invalid next commands in CLI envelope`);
      return { result, envelope };
    };
    const work = async (verb: string, stage: 'cold' | 'pull' | 'noop') => {
      const call = await ask(verb, ['--no-marker'], true);
      const data = call.envelope?.data;
      const stats = syncWork(data, call.result.stderr);
      const labelAt = `${label} ${stage}`;
      const work = [stats.changed, stats.parsed, stats.extractionReused, stats.checkpoint_bytes];
      if (
        data?.complete !== true ||
        work.includes(null) ||
        stats.elapsed_ms === null ||
        !Array.isArray(data.problems) ||
        !data.problems.every(text) ||
        (!legacy && typeof data.resolution_fallback !== 'string')
      )
        failures.push(`${labelAt}: missing or incomplete sync diagnostics`);
      if (data?.loaded_from !== (stage === 'cold' ? 'none' : 'own') || data.discarded !== '')
        failures.push(`${labelAt}: unexpected cache source or discarded index`);
      if (
        !legacy &&
        (stats.resolved === null || stats.reused === null || stats.republished === null)
      )
        failures.push(`${labelAt}: candidate is missing resolution work counters`);
      if (
        stage === 'noop' &&
        (work.some((n) => n !== 0) ||
          [stats.resolved, stats.reused, stats.republished].some((n) => n !== null && n !== 0) ||
          (!legacy && (stats.restored !== false || stats.materialized !== false)) ||
          stats.fallback)
      )
        failures.push(`${labelAt}: no-op did work`);
      if (stage === 'pull') {
        const fallback = legacy && p.baselineFallback;
        if (Boolean(stats.fallback) !== fallback)
          failures.push(
            `${labelAt}: expected fallback=${fallback}, got ${stats.fallback ?? 'none'}`,
          );
        if (!legacy) {
          const mustRestore = p.baselineFallback || Boolean(stats.changed);
          const restored = mustRestore ? stats.restored === true : stats.restored !== null;
          if (!restored || stats.materialized !== false)
            failures.push(`${labelAt}: expected restored=true and materialized=false`);
          if (
            (stats.resolved ?? Infinity) > p.maxResolved ||
            (stats.republished ?? Infinity) > p.maxRepublished ||
            (stats.reused ?? -1) < Math.max(p.minReused, Number(p.baselineFallback)) ||
            (p.baselineFallback && (!stats.changed || !stats.resolved || !stats.republished))
          )
            failures.push(`${labelAt}: out-of-bounds resolution or republication work`);
        }
      }
      return { stats, process_elapsed_ms: call.result.ms, ...call };
    };
    await checkout(warm ? p.old : p.target, true);
    const version = await engine(['--version']);
    if (version.code !== 0 || version.signal || version.timedOut || !version.stdout.trim())
      failures.push(`${label}: could not identify the binary`);
    if (legacy && version.stdout.trim() !== '1.4.0')
      failures.push(`${label}: expected version 1.4.0`);
    const init = await work('init', 'cold');
    const sentinel = async () => {
      const { envelope } = await ask('symbol', [p.sentinel.symbol]);
      const symbols = at(envelope?.data, 'symbols');
      if (!Array.isArray(symbols)) return [];
      return symbols
        .filter((item: unknown) => at(item, 'path') === p.sentinel.path)
        .map((item: unknown) =>
          ['path', 'name', 'kind', 'line', 'end_line', 'signature'].map((key) => at(item, key)),
        );
    };
    const oldSentinel = warm ? await sentinel() : null;
    if (warm) await checkout(p.target, false);
    const pull = warm ? await work('sync', 'pull') : null;
    const noop = await work('sync', 'noop');
    const answers = [];
    for (const { name, args } of queries(p)) {
      const [verb = '', ...operands] = args;
      const answer = await ask(verb, operands);
      answers.push({ name, args, ...answer });
      if (name === 'sentinel' && at(answer.envelope?.data, 'subject', 'path') !== p.sentinel.path)
        failures.push(`${label}: sentinel not found at ${p.sentinel.path}`);
      if (name === 'explore') {
        const rendered = at(answer.envelope?.data, 'text');
        const missing = missingFacts(text(rendered) ? rendered : '', p.exploreEvidence);
        if (missing.length)
          failures.push(`${label}: explore missing evidence: ${missing.join(', ')}`);
      }
    }
    if (
      oldSentinel &&
      (oldSentinel.length === 0 || JSON.stringify(oldSentinel) !== JSON.stringify(await sentinel()))
    )
      failures.push(`${label}: unchanged sentinel definition differs after replay`);
    const timings = [];
    if (warm) {
      for (const { name, args } of answers.filter(
        (q) => q.name === 'relations' || q.name === 'explore',
      )) {
        const samples = [];
        for (let i = 0; i < SAMPLES; i++) samples.push(await engine([...args, '--root', root]));
        const metrics = measure(samples, name === 'explore' ? p.exploreEvidence : []);
        if (!metrics.process_elapsed_ms)
          failures.push(`${label} ${name}: failed warm text samples`);
        if (metrics.samples.some((sample) => sample.missingEvidence.length > 0))
          failures.push(`${label} ${name}: warm text samples dropped required evidence`);
        timings.push({ name, args, ...metrics });
      }
    }
    return { binary, version, init, oldSentinel, pull, noop, answers, timings };
  }

  const reference = base ? await arm('baseline', base, true, true) : null;
  const warm = await arm('candidate', candidate, true);
  const clean = await arm('clean', candidate, false);
  for (const answer of warm.answers) {
    const expected = clean.answers.find((q) => q.name === answer.name);
    const normalized = (env: Envelope | null | undefined) => {
      if (!env?.data || !Array.isArray(env.next) || !env.next.every(text)) return null;
      const root = String(at(env.data, 'index', 'root'));
      return JSON.stringify(normalize(env, answer.args[0] ?? '', root));
    };
    if (normalized(expected?.envelope) !== normalized(answer.envelope))
      failures.push(`candidate ${answer.name}: warm answer differs from clean target`);
  }
  const proved = base && failures.length === 0;
  const incident = p.baselineFallback ? (proved ? 'reproduced' : 'unverified') : 'control';
  return { case: p, delta, reference, warm, clean, incident, failures };
}

export async function historySyncMain(argv: string[]): Promise<number> {
  const { positional, values } = parseArgs(argv, ['--against']);
  const cases = parseCases(await Bun.file(join(REPO_ROOT, HISTORY_LIST)).json());
  for (const name of positional) {
    if (!cases.some((p) => p.name === name)) throw new QaError(`unknown history-sync case ${name}`);
  }
  const baseline = values['--against'] === undefined ? undefined : resolve(values['--against']);
  if (baseline && !existsSync(baseline)) throw new QaError(`no baseline at ${baseline}`);
  const candidate = ulspBin();
  if (baseline && realpathSync(baseline) === realpathSync(candidate))
    throw new QaError('candidate and baseline must be separate binaries');
  const digest = async (binary: string) => {
    const hash = new Bun.CryptoHasher('sha256');
    for await (const chunk of Bun.file(binary).stream()) hash.update(chunk);
    return { path: binary, sha256: hash.digest('hex') };
  };
  const binaries = {
    candidate: await digest(candidate),
    baseline: baseline ? await digest(baseline) : null,
  };
  if (binaries.candidate.sha256 === binaries.baseline?.sha256)
    throw new QaError('candidate and baseline have identical bytes');
  const out = join(reportDir(new Date()), 'history-sync.json');
  const runs = [];
  let status = 0;
  if (!baseline)
    step('Candidate parity only. Incident proof requires verified 1.4.0 via --against.');
  for (const p of cases.filter(({ name }) => !positional.length || positional.includes(name))) {
    step(`${p.name}: ${p.old.slice(0, 12)} to ${p.target.slice(0, 12)}`);
    try {
      const report = await replayHistory(p, candidate, baseline);
      runs.push(report);
      for (const why of report.failures) fail(`${p.name}: ${why}`);
      if (report.failures.length) status = 1;
    } catch (error) {
      const message = error instanceof Error ? error.message : String(error);
      runs.push({ case: p, failures: [message] });
      fail(`${p.name}: ${message}`);
      status = 1;
    }
    writeReport(out, { binaries, runs });
  }
  console.log(`history-sync: ${out}`);
  return status;
}
