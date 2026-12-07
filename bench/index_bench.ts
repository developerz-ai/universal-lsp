// Indexer macro bench (docs/engine/performance.md): runs the `ulsp` CLI
// against a corpus and prints the table the performance doc records.
//
//   bun run bench/index_bench.ts <corpus> --ulsp build/prof/ulsp \
//       [--settle-bench build/prof/tests/engine/index/engine_settle_bench] \
//       [--edit <file relative to the corpus>] [--query <name>] [--runs 5] [--json]
//
// The corpus is never written: its tracked files (or the whole tree, when it
// is not a git checkout) are copied into a scratch directory, the cache lives
// in a scratch XDG_CACHE_HOME, and every verb runs with --no-marker. Times are
// wall clock; RSS is the peak resident set (`/usr/bin/time -f %M`). Macro
// numbers are a nightly trend, never a PR gate (runner noise).
import { spawnSync } from 'node:child_process';
import {
  cpSync,
  existsSync,
  mkdirSync,
  mkdtempSync,
  readFileSync,
  rmSync,
  writeFileSync,
} from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

type Args = {
  corpus: string;
  ulsp: string;
  settleBench?: string;
  edit?: string;
  query: string;
  runs: number;
  json: boolean;
};

function parse(argv: string[]): Args {
  const value = (flag: string) => {
    const at = argv.indexOf(flag);
    if (at < 0) return undefined;
    const v = argv[at + 1];
    if (v === undefined) throw new Error(`${flag} needs a value`);
    argv.splice(at, 2);
    return v;
  };
  const ulsp = value('--ulsp');
  const settleBench = value('--settle-bench');
  const edit = value('--edit');
  const query = value('--query') ?? 'main';
  const runs = Number(value('--runs') ?? '5');
  const json = argv.includes('--json');
  const positional = argv.filter((a) => a !== '--json');
  if (positional.length !== 1 || !ulsp) {
    throw new Error(
      'usage: index_bench.ts <corpus> --ulsp <binary> [--settle-bench <binary>] [--edit <file>] [--query <name>] [--runs N] [--json]',
    );
  }
  if (!Number.isInteger(runs) || runs < 1)
    throw new Error(`--runs ${runs}: pass a positive integer`);
  return {
    corpus: resolve(positional[0]),
    ulsp: resolve(ulsp),
    settleBench: settleBench && resolve(settleBench),
    edit,
    query,
    runs,
    json,
  };
}

type Run = { seconds: number; rssKb: number; stdout: string };

const hasTime = existsSync('/usr/bin/time');

function run(cmd: string[], env: Record<string, string>): Run {
  const argv = hasTime ? ['/usr/bin/time', '-f', '__BENCH__ %e %M', ...cmd] : cmd;
  const start = performance.now();
  const r = spawnSync(argv[0], argv.slice(1), {
    env: { ...process.env, ...env },
    encoding: 'utf8',
    maxBuffer: 1 << 28,
  });
  const wall = (performance.now() - start) / 1000;
  if (r.error) throw r.error;
  const line = (r.stderr ?? '').split('\n').find((l) => l.startsWith('__BENCH__'));
  const [, secs, rss] = line ? line.split(' ') : ['', String(wall), '0'];
  // Exit 1 is a verdict (no match), not a failure; anything above is.
  if ((r.status ?? 4) > 1) throw new Error(`${cmd.join(' ')} exited ${r.status}: ${r.stderr}`);
  return { seconds: Number(secs), rssKb: Number(rss), stdout: r.stdout ?? '' };
}

function median(xs: number[]): number {
  const s = [...xs].sort((a, b) => a - b);
  return s[Math.floor(s.length / 2)];
}

function copyCorpus(from: string, to: string) {
  const git = spawnSync('git', ['-C', from, 'ls-files', '-z'], {
    encoding: 'utf8',
    maxBuffer: 1 << 28,
  });
  if (git.status === 0 && git.stdout.length > 0) {
    for (const rel of git.stdout.split('\0').filter(Boolean)) {
      const src = join(from, rel);
      if (!existsSync(src)) continue; // deleted in the worktree
      const dst = join(to, rel);
      mkdirSync(join(dst, '..'), { recursive: true });
      cpSync(src, dst, { dereference: false });
    }
    for (const ignore of ['.gitignore']) {
      if (existsSync(join(from, ignore))) cpSync(join(from, ignore), join(to, ignore));
    }
    return;
  }
  cpSync(from, to, { recursive: true });
}

function duBytes(dir: string): number {
  const r = spawnSync('du', ['-sb', dir], { encoding: 'utf8' });
  return Number((r.stdout ?? '0').split('\t')[0]);
}

function main() {
  const args = parse(process.argv.slice(2));
  const scratch = mkdtempSync(join(tmpdir(), 'ulsp-bench-'));
  const corpus = join(scratch, 'corpus');
  const env = { XDG_CACHE_HOME: join(scratch, 'xdg') };
  try {
    copyCorpus(args.corpus, corpus);
    const ulsp = (...rest: string[]) => [args.ulsp, ...rest];
    const rows: { metric: string; value: string; target: string }[] = [];
    const row = (metric: string, value: string, target = '') =>
      rows.push({ metric, value, target });

    const init = run(ulsp('init', corpus, '--no-marker'), env);
    row(
      'cold init',
      `${init.seconds.toFixed(2)} s, ${(init.rssKb / 1024).toFixed(0)} MB RSS`,
      '1M LOC ≤ 8 s',
    );
    row('cache size', `${(duBytes(join(scratch, 'xdg')) / 1e6).toFixed(0)} MB`, '≤ 0.5× source');

    const noop = Array.from({ length: args.runs }, () =>
      run(ulsp('sync', corpus, '--no-marker'), env),
    );
    row('no-op sync', `${(median(noop.map((r) => r.seconds)) * 1000).toFixed(0)} ms`, '≤ 200 ms');

    for (const verb of ['search', 'symbol', 'relations', 'impact']) {
      const rs = Array.from({ length: args.runs }, () =>
        run(ulsp(verb, args.query, '--root', corpus), env),
      );
      row(
        `warm CLI \`${verb}\``,
        `${(median(rs.map((r) => r.seconds)) * 1000).toFixed(0)} ms, ${(Math.max(...rs.map((r) => r.rssKb)) / 1024).toFixed(0)} MB RSS`,
        '≤ 250 ms',
      );
    }

    if (args.edit) {
      const file = join(corpus, args.edit);
      const original = readFileSync(file, 'utf8');
      const syncs: Run[] = [];
      for (let i = 0; i < Math.max(3, Math.min(args.runs, 5)); i++) {
        writeFileSync(file, `${original}\n// bench edit ${i}\n`);
        syncs.push(run(ulsp('sync', corpus, '--no-marker'), env));
      }
      writeFileSync(file, original);
      run(ulsp('sync', corpus, '--no-marker'), env);
      row(
        'CLI sync after a 1-file edit',
        `${median(syncs.map((r) => r.seconds)).toFixed(2)} s, ${(Math.max(...syncs.map((r) => r.rssKb)) / 1024).toFixed(0)} MB RSS`,
      );
      if (args.settleBench) {
        const s = run([args.settleBench, corpus, args.edit, '40'], env);
        for (const line of s.stdout.trim().split('\n'))
          row('in-process (engine_settle_bench)', line);
      }
    }

    if (args.json) {
      console.log(JSON.stringify({ corpus: args.corpus, rows }, null, 2));
      return;
    }
    console.log(`corpus: ${args.corpus}\n`);
    console.log('| metric | value | target |\n| --- | --- | --- |');
    for (const r of rows) console.log(`| ${r.metric} | ${r.value} | ${r.target} |`);
  } finally {
    rmSync(scratch, { recursive: true, force: true });
  }
}

main();
