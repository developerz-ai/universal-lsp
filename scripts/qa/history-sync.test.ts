import { expect, it } from 'bun:test';
import { join } from 'node:path';

import {
  HISTORY_LIST,
  type HistoryCase,
  parseCases,
  parseDelta,
  replayHistory,
  syncWork,
} from './history-sync.ts';
import { REPO_ROOT } from './lib/paths.ts';
import type { Timed } from './lib/proc.ts';
import { COMMANDS } from './main.ts';

const project: HistoryCase = {
  name: 'test',
  url: 'https://github.com/example/project',
  old: 'a'.repeat(40),
  target: 'b'.repeat(40),
  baselineFallback: true,
  deltaFiles: 4,
  maxResolved: 5,
  maxRepublished: 5,
  minReused: 1,
  sentinel: { path: 'stable.py', symbol: 'stable' },
  symbol: 'changed',
  file: 'edit.py',
  question: 'changed',
  exploreEvidence: ['edit.py'],
};

const fallback = 'cached resolutions unusable, re-resolving every file: reason';
const ran = (argv: string[], stdout: string, stderr = ''): Timed => ({
  argv,
  stdout,
  stderr,
  code: 0,
  signal: null,
  timedOut: false,
  ms: 5,
  rssKib: null,
  cpuMs: null,
});

it('registers history-sync and validates the public exact-commit manifest', async () => {
  expect(COMMANDS.some(({ usage }) => usage.startsWith('bin/qa history-sync '))).toBe(true);
  const manifest = await Bun.file(join(REPO_ROOT, HISTORY_LIST)).json();
  expect(parseCases(manifest).length).toBeGreaterThan(0);
  for (const bad of [
    { old: 'main' },
    { target: project.old },
    { url: 'https://github.com/example/project?sslVerify=false' },
    { url: 'https://github.com/example/..' },
    { name: '../case' },
    { file: '-e' },
    { sentinel: { path: '../stable.py', symbol: 'stable' } },
  ]) {
    expect(() => parseCases({ cases: [{ ...project, ...bad }] })).toThrow();
  }
});

it('keeps adds, edits, renames and deletes, even when a path contains whitespace', () => {
  expect(
    parseDelta('A\0add.py\0M\0edit.py\0R100\0old name.py\0new\tname.py\0D\0gone.py\0'),
  ).toEqual([
    { status: 'A', paths: ['add.py'] },
    { status: 'M', paths: ['edit.py'] },
    { status: 'R100', paths: ['old name.py', 'new\tname.py'] },
    { status: 'D', paths: ['gone.py'] },
  ]);
  expect(() => parseDelta('R100\0only-one-path\0')).toThrow();
});

it('keeps extraction reuse separate from reported resolution work', () => {
  expect(syncWork({ reused: 68 }, `note: ${fallback}`)).toMatchObject({
    extractionReused: 68,
    resolved: null,
    reused: null,
    republished: null,
    fallback: `note: ${fallback}`,
  });
  expect(
    syncWork({ files_resolved: 0, resolutions_reused: 0, files_republished: 0 }, ''),
  ).toMatchObject({ resolved: 0, reused: 0, republished: 0, fallback: null });
});

type Fault =
  | 'certainty'
  | 'line'
  | 'text'
  | 'source-epoch'
  | 'pagination'
  | 'left-out'
  | 'pending'
  | 'cold-cache'
  | 'wrong-head'
  | 'fake-reuse'
  | 'materialized'
  | 'not-restored'
  | 'missing-restored'
  | 'missing-materialized'
  | 'missing-fallback'
  | 'missing-baseline-fallback'
  | 'missing-baseline';

async function replay(fault?: Fault) {
  const roots = new Map<string, string>();
  const caches = new Map<string, Set<string | undefined>>();
  const initialized = new Set<string>();
  const syncs = new Set<string>();
  const loadedFromOld = new Set<string>();
  const baseline = fault === 'missing-baseline' ? undefined : '/baseline';
  const result = await replayHistory(project, '/candidate', baseline, {
    async git(args) {
      const [verb, , , root, commit] = args;
      if (verb === 'worktree' && root && commit) roots.set(root, commit);
      if (verb === '-C' && typeof args[1] === 'string') {
        if (args[2] === 'checkout' && args[4]) roots.set(args[1], args[4]);
        if (args[2] === 'rev-parse')
          return fault === 'wrong-head' ? '' : (roots.get(args[1]) ?? '');
      }
      if (verb === 'diff' && args.includes('--name-status')) {
        return 'A\0add.py\0M\0edit.py\0R100\0old.py\0new.py\0D\0gone.py\0';
      }
      return '';
    },
    async engine(argv, opts) {
      const [binary = '', verb] = argv;
      const json = argv.includes('--json');
      const rootFlag = argv.indexOf('--root');
      const subject = argv[json ? rootFlag + 2 : 2];
      if (verb === '--version') return ran(argv, binary === '/baseline' ? '1.4.0' : '1.5.0');
      const root = opts.cwd ?? '';
      const track = caches.get(root) ?? new Set();
      track.add(opts.env?.XDG_CACHE_HOME);
      caches.set(root, track);
      const loaded = initialized.has(root);
      const cold = verb === 'init';
      const before = roots.get(root) === project.old;
      if (cold) initialized.add(root);
      const oldEngine = binary === '/baseline';
      const dirty = verb === 'sync' && loadedFromOld.has(root) && !before;
      const first = dirty && !syncs.has(root);
      if (dirty) syncs.add(root);
      const warm = loadedFromOld.has(root);
      const epoch = warm ? 2 : 1;
      const index = {
        root,
        cache_dir: join(opts.env?.XDG_CACHE_HOME ?? '', 'ulsp', 'test'),
        epoch,
        reconciled: true,
        pending_files: fault === 'pending' ? 1 : 0,
        pending: [],
        left_out_source: Number(!warm && fault === 'left-out'),
        left_out: [],
        git_index_problem: '',
        load: { open_ms: epoch, decode_ms: 1, publish_ms: 0 },
        ...(cold && { files: 9, symbols: 12 }),
      };
      const stale = fault === 'cold-cache' && first;
      const candidatePull = !oldEngine && first;
      const counts = oldEngine
        ? {}
        : {
            files_resolved: first ? 4 : cold ? 9 : 0,
            ...(candidatePull && fault === 'fake-reuse'
              ? {}
              : { resolutions_reused: first ? 5 : 0 }),
            files_republished: first ? 4 : cold ? 9 : 0,
            ...(candidatePull && fault === 'missing-restored'
              ? {}
              : { restored: first && fault !== 'not-restored' }),
            ...(candidatePull && fault === 'missing-materialized'
              ? {}
              : { materialized: candidatePull && fault === 'materialized' }),
            ...(candidatePull && fault === 'missing-fallback' ? {} : { resolution_fallback: '' }),
          };
      const symbol = {
        path: subject === 'stable' ? 'stable.py' : 'edit.py',
        kind: 'function',
        name: subject,
        line: 1,
        end_line: 2,
        handle: '#a1b2c3',
      };
      const summary = verb === 'explore' ? '1 definition' : 'ok';
      const depth = !warm && fault === 'pagination' ? ' --depth=2' : '';
      const next = verb === 'explore' ? [`ulsp impact${depth} --root=${root} '#a1b2c3'`] : [];
      const dataText = [
        'status: ok',
        `summary: ${summary}`,
        `index: epoch ${epoch} · pending 0 files`,
        '',
        'edit.py:1 changed',
        `  2 | index: epoch ${!warm && fault === 'source-epoch' ? 4 : 3} · pending 0 files`,
        ...(!warm && fault === 'text' ? ['new evidence'] : []),
        '',
        ...next.map((call) => `next: ${call}`),
        '',
      ].join('\n');
      const data =
        verb === 'init' || verb === 'sync'
          ? {
              index,
              ...counts,
              changed: cold ? 9 : first ? 4 : 0,
              parsed: cold ? 9 : first ? 3 : 0,
              reused: first ? 5 : 0,
              complete: true,
              discarded: '',
              checkpoint_bytes: cold || first ? 1 : 0,
              elapsed_ms: 4,
              loaded_from: !stale && loaded ? 'own' : 'none',
              marker: false,
              problems:
                oldEngine && first && fault !== 'missing-baseline-fallback' ? [fallback] : [],
            }
          : {
              index,
              ...(verb === 'explore' && { text: dataText }),
              ...(verb === 'symbol' && { symbols: [symbol] }),
              ...(verb === 'relations' && {
                subject: symbol,
                incoming: [
                  {
                    ...symbol,
                    path: 'use.py',
                    edge: 'calls',
                    use_lines: [fault === 'line' && !warm ? 3 : 2],
                    provenance: fault === 'certainty' && !warm ? 'heuristic' : 'scope',
                    candidates: 1,
                  },
                ],
                outgoing: [],
                total_incoming: 1,
                total_outgoing: 0,
                truncated: false,
              }),
              ...(verb === 'impact' && { changed: [symbol], dependents: [], files: [], tests: [] }),
              ...(verb === 'affected' && { all: false, sure: [], doubts: [], not_indexed: [] }),
            };
      if (cold && before) loadedFromOld.add(root);
      return ran(
        argv,
        json ? JSON.stringify({ status: 'ok', summary, data, next }) : 'edit.py:1 changed',
      );
    },
  });
  return { result, caches };
}

it('replays isolated baseline and candidate histories and compares against a clean target', async () => {
  const { result, caches } = await replay();
  expect(result.failures).toEqual([]);
  expect(caches.size).toBe(3);
  const homes = [...caches.values()].map((cache) => [...cache]);
  expect(homes.every((home) => home.length === 1 && home[0])).toBe(true);
  expect(new Set(homes.flat()).size).toBe(3);
  expect(result.reference?.pull?.stats.reused).toBeNull();
  expect(result.incident).toBe('reproduced');
  expect(result.warm.init.stats.elapsed_ms).toBe(4);
  expect(result.warm.init.process_elapsed_ms).toBe(5);
  expect(result.warm.pull?.stats.restored).toBe(true);
  expect(result.warm.pull?.stats.materialized).toBe(false);
  expect(result.warm.pull?.stats.reused).toBe(5);
  expect(result.warm.noop.stats.reused).toBe(0);
  expect(result.warm.timings[0]).toMatchObject({
    sampleCount: 10,
    process_elapsed_ms: { p50: 5, p95: 5 },
    bytes: { p50: 17, p95: 17 },
    estimatedTokens: { p50: 5, p95: 5 },
  });
});

it('retains coverage, provenance, line identity, rendered evidence and next commands', async () => {
  for (const [fault, query] of [
    ['certainty', 'relations'],
    ['line', 'relations'],
    ['text', 'explore'],
    ['source-epoch', 'explore'],
    ['pagination', 'explore'],
    ['left-out', 'sentinel'],
  ] as const) {
    expect((await replay(fault)).result.failures).toContain(
      `candidate ${query}: warm answer differs from clean target`,
    );
  }
});

it('fails closed on missing proof, materialization, a pending index or a wrong checkout', async () => {
  for (const [fault, diagnostic] of [
    ['pending', 'not a settled index'],
    ['cold-cache', 'unexpected cache source'],
    ['fake-reuse', 'missing resolution work counters'],
    ['materialized', 'expected restored=true and materialized=false'],
    ['not-restored', 'expected restored=true and materialized=false'],
    ['missing-restored', 'expected restored=true and materialized=false'],
    ['missing-materialized', 'expected restored=true and materialized=false'],
    ['missing-fallback', 'missing or incomplete sync diagnostics'],
    ['missing-baseline-fallback', 'expected fallback=true'],
  ] as const) {
    expect((await replay(fault)).result.failures.join('\n')).toContain(diagnostic);
  }
  expect((await replay('missing-baseline')).result.incident).toBe('unverified');
  await expect(replay('wrong-head')).rejects.toThrow('expected');
});
