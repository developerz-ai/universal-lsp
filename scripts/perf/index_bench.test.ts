// The macro bench's readers of its bench binaries (bench/index_bench.ts): a
// format drift there turns into a "missing" metric on the release's gate, far
// from the change that caused it.
import { describe, expect, it } from 'bun:test';
import { dirname, join } from 'node:path';

import { checkTakenIn, commentFor, jsonLine, run, searchMetrics } from '../../bench/index_bench.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { importClosure } from '../lib/script-imports.ts';
import { holds } from '../lib/workflow-if.ts';

describe('index bench readers', () => {
  it('reads a bench json line and names the bench that printed none', () => {
    expect(
      jsonLine('/x/engine_mcp_bench', 'index: 3 files\njson {"explore_p99_ms":4.5}\n'),
    ).toEqual({
      explore_p99_ms: 4.5,
    });
    expect(() => jsonLine('/x/engine_mcp_bench', 'no line\n')).toThrow('engine_mcp_bench');
  });

  it('reads the search table: exact p99, and the worse fuzzy p99', () => {
    const table = [
      'symbols 1000000  table 2129 ms  index build 18212 ms  (checksum 8439)',
      'query (500 each)         p50 ms   p99 ms   max ms',
      'exact lookup              0.002    0.004    0.008',
      'exact name, ranked        0.126    2.788    8.225',
      'fuzzy fragment            1.480    4.567    9.085',
      'fuzzy typo                1.002    3.898    8.248',
    ].join('\n');
    expect(searchMetrics(table)).toEqual({
      search_exact_p99_ms: 0.004,
      search_fuzzy_p99_ms: 4.567,
    });
    expect(() => searchMetrics('symbols 1\n')).toThrow('exact lookup');
  });

  // Where nothing has the name, `ulsp impact` ends with 1 in 70% of the time (ripgrep).
  it('times no command that failed or had no answer', () => {
    const bun = (code: string) => run([process.execPath, '-e', code], {}).stdout;
    expect(bun('console.log("found")')).toBe('found\n');
    expect(() => bun('console.error("no symbol matches"); process.exit(1)')).toThrow(
      /exited 1: no symbol matches/,
    );
  });

  it('says where it starts that it is for Linux, and wraps no command in a BSD time', async () => {
    using scratch = scratchDir('ulsp-bench-mac-');
    const mac = join(scratch.dir, 'mac.ts');
    await Bun.write(mac, "Object.defineProperty(process, 'platform', { value: 'darwin' });\n");
    const bench = `${REPO_ROOT}/bench/index_bench.ts`;
    const bun = (...args: string[]) => run([process.execPath, '--preload', mac, ...args], {});
    expect(() => bun(bench, scratch.dir, '--ulsp', 'ulsp')).toThrow(/Linux only: .*GNU/);
    const code = `const { run } = await import(${JSON.stringify(bench)}); console.log(run(['echo'], {}).rssKb)`;
    expect(bun('-e', code).stdout).toBe('NaN\n');
  });

  it('times no sync that missed the edit', () => {
    checkTakenIn('changed 1 files\n');
    expect(() => checkTakenIn('changed 0 files\n')).toThrow('changed 0 files');
    expect(() => checkTakenIn('')).toThrow('took in the edit');
  });

  it('edits stay comments in the file language', () => {
    expect(commentFor('a/b.py')).toBe('#');
    expect(commentFor('a/b.rs')).toBe('//');
    expect(commentFor('a/b.lua')).toBe('--');
  });

  // `bench/**` and `scripts/perf/**` started it for six of thirteen merged pull requests that changed
  // nothing it reads, 16 minutes at every push of each.
  it('perf.yml runs on a PR that changes what it reads there, and on no other', async () => {
    const yml = await Bun.file(`${REPO_ROOT}/.github/workflows/perf.yml`).text();
    const { on, jobs } = Bun.YAML.parse(yml) as {
      on: { pull_request: { paths: string[] } };
      jobs: Record<
        string,
        { env: { CORPORA: string }; steps: Array<{ id?: string; if?: string; run?: string }> }
      >;
    };
    const { env, steps } = jobs.indexer as (typeof jobs)[string];
    /** The steps that run at `event` where the benches went well and the trend ended so. */
    const ran = (event: string, trend: string) => {
      const context = { github: { event_name: event }, steps: { bench: { outcome: 'success' } } };
      const goesOn = ({ if: when }: { if?: string }) =>
        // GitHub's own "nothing failed", unless the condition asks for a status itself.
        (trend === 'success' || /\b(?:always|cancelled|failure)\(\)/.test(when ?? '')) &&
        holds(when, context);
      return steps.filter(goesOn).map((step) => step.run ?? '');
    };
    // The API that the trend asks failed at a release, and nobody compared its numbers.
    expect(steps.some(({ id }) => id === 'bench')).toBe(true);
    expect(ran('workflow_dispatch', 'failure').join('\n')).toContain('scripts/perf/gate.ts');
    const onPulls = ran('pull_request', 'success');
    const scripts = onPulls.flatMap((run) =>
      [...run.matchAll(/bun run ((?:bench|scripts\/perf)\/\S+\.ts)/g)].map((m) => m[1] ?? ''),
    );
    const binaries = [...onPulls.join('\n').matchAll(/build\/perf\/(tests\/\S+\/(\w+_bench))\b/g)];
    expect(binaries.length).toBeGreaterThanOrEqual(3);
    const sources = await Promise.all(
      binaries.map(async ([, path = '', target = '']) => {
        const dir = dirname(path);
        const cmake = await Bun.file(`${REPO_ROOT}/${dir}/CMakeLists.txt`).text();
        const source = cmake.match(new RegExp(`add_executable\\(${target} (\\S+)\\)`))?.[1];
        if (!source) throw new Error(`${dir}/CMakeLists.txt declares no ${target}`);
        return `${dir}/${source}`;
      }),
    );
    // Theirs too, as far as they are the bench's own: scripts/lib is every script's.
    const loaded = (await importClosure(REPO_ROOT, scripts)).filter(
      (file) => !file.startsWith('scripts/lib/'),
    );
    expect(loaded).toEqual(['bench/index_bench.ts', 'scripts/perf/gate.ts']);
    const baselines = env.CORPORA.split(' ').map((corpus) => `bench/baselines/${corpus}.json`);
    expect([...on.pull_request.paths].sort()).toEqual(
      [...loaded, ...baselines, ...sources, '.github/workflows/perf.yml'].sort(),
    );
  });
});
