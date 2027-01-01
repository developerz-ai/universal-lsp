import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdirSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { profdataOf } from './native-build.ts';
import { count, merged, packed, SYSTEMS, tarOf, UNFINISHED, WORK_MS } from './profile.ts';

setDefaultTimeout(60_000);

/**
 * What is wrong with an `ulsp`: the command that leaves no counts, that hangs, or that ends with 1, and the
 * tool that answers with an error.
 */
interface Fault {
  refuses?: string;
  silent?: string;
  hangs?: string;
  fails?: string;
}

/**
 * An `ulsp` that says what the workload reads, and leaves its counts at the end but where `silent` says.
 * A served session loads its index first: until it was waited for twice it knows no references, as the
 * real one that counts, which is slower than the one on this machine.
 */
const program = ({ refuses, silent, hangs, fails }: Fault) => `#!${process.execPath}
import { appendFileSync, writeFileSync } from 'node:fs';
const args = process.argv.slice(2);
appendFileSync(process.cwd() + '.asked', args.join(' ') + '\\n');
let waited = 0;
const text = (said, isError = false) => ({ content: [{ type: 'text', text: said }], isError });
const wrong = ({ name, arguments: args }) => name === '${refuses}' || (name === 'symbol' && !args.handle);
const results = {
  'tools/list': () => ({ tools: [{ name: 'explore', inputSchema: { type: 'object', properties: { query: { type: 'string' } }, required: ['query'] } }, { name: 'symbol', inputSchema: { type: 'object', properties: { handle: { type: 'string' } } } }, { name: 'rename', inputSchema: { type: 'object' } }] }),
  'tools/call': (call) => wrong(call) ? text('problem: ' + call.name + ' cannot', true) : call.name === 'settle' ? text(++waited < 2 ? 'status: partial\\n' : 'status: ok\\n') : waited < 2 ? undefined : text('status: ok\\n'),
  'ulsp/settle': () => ({ settled: ++waited > 1, folders: [] }),
  'textDocument/documentSymbol': () => [{ selectionRange: { start: { line: 0, character: 4 } } }],
  'textDocument/references': () => waited < 2 ? undefined : [],
};
const answer = ({ id, method, params }) => {
  const result = (results[method] ?? (() => ({})))(params);
  const error = { code: -32803, message: 'the index is still being loaded' };
  return { jsonrpc: '2.0', id, ...(result === undefined ? { error } : { result }) };
};
const note = (said) => {
  if (said.method) appendFileSync(process.cwd() + '.asked', '  ' + said.method + '\\n');
  if (said.method === 'textDocument/didOpen') writeFileSync(process.cwd() + '.opened', said.params.textDocument.uri);
};
if (args[0] === '${hangs}') await new Promise(() => setInterval(() => {}, 1e6));
if (args[0] === '${fails}') process.exitCode = 1;
if (args[0] === 'search' && !process.cwd().endsWith('empty')) console.log('{"handles":["#abc123","#abc124"]}');
if (args[0] === 'symbol') console.log(args.includes('--json') ? '{"data":{"symbols":[{"path":"src/a.py"}]}}' : 'f  #abc123  src/a.py:1');
if (args[1] === '--mcp')
  for await (const line of console) {
    if (line === '') continue;
    const said = JSON.parse(line);
    note(said);
    if (said.id !== undefined) console.log(JSON.stringify(answer(said)));
  }
if (args[1] === '--lsp') {
  let text = '';
  read: for await (const chunk of Bun.stdin.stream()) {
    text += new TextDecoder().decode(chunk);
    for (let m; (m = /^Content-Length: (\\d+)\\r\\n\\r\\n/.exec(text)) && text.length >= m[0].length + +m[1]; ) {
      const said = JSON.parse(text.slice(m[0].length, m[0].length + +m[1]));
      text = text.slice(m[0].length + +m[1]);
      note(said);
      if (said.method === 'exit') break read;
      if (said.id === undefined || said.method === '${hangs}') continue;
      const body = JSON.stringify(answer(said));
      process.stdout.write('Content-Length: ' + body.length + '\\r\\n\\r\\n' + body);
    }
  }
}
if (args[0] !== '${silent}') writeFileSync(process.env.LLVM_PROFILE_FILE.replace('%p', process.pid), 'counts');
`;

/** Counts it at work in projects of some fifty files, of which nothing is found in an `empty` one. */
async function counted(
  fault: Fault = {},
  names = ['project'],
  limits?: { patienceMs: number; workMs: number },
) {
  using scratch = scratchDir('ulsp-profile-test-');
  const { dir } = scratch;
  const binary = join(dir, 'ulsp.mjs');
  await Bun.write(binary, program(fault));
  chmodSync(binary, 0o755);
  const projects = names.map((name) => join(dir, name));
  for (const project of projects) {
    for (let i = 10; i < 60; i++) await Bun.write(join(project, `src/${i}.py`), 'x = 1');
    await Bun.write(join(project, 'src/a.py'), 'def f(): pass\n');
    await Bun.write(join(project, 'a.py'), 'x = 1\n');
  }
  mkdirSync(join(dir, 'work'));
  const failed = await count(binary, projects, join(dir, 'work'), limits);
  const last = projects.at(-1);
  const asked = Bun.file(`${last}.asked`);
  const opened = Bun.file(`${last}.opened`);
  return {
    failed,
    asked: (await asked.exists()) ? (await asked.text()).trimEnd().split('\n') : [],
    counts: readdirSync(join(dir, 'work/counts')).length,
    edited: await Bun.file(`${last}/src/48.py`).text(),
    opened: (await opened.exists()) && (await opened.text()).replace(/^.*\/project\//, ''),
  };
}

describe('the work that a profile is taken from', () => {
  it('indexes, asks, edits, syncs, and ends a session of each protocol', async () => {
    const { failed, asked, counts, edited } = await counted();
    expect(failed).toEqual([]);
    const steps = asked.filter((line) => !line.startsWith('  ')).map((line) => line.split(' ')[0]);
    expect(steps).toEqual([
      ...['init', 'explore', 'search'],
      ...['symbol', 'relations', 'impact', 'symbol', 'relations', 'impact'],
      ...['path', 'map', 'sync', 'affected', 'symbol', 'serve', 'serve'],
    ]);
    expect(counts).toBe(steps.length);
    expect(edited).toBe('x = 1\n');
    expect(asked.slice(-2)).toEqual(['  shutdown', '  exit']);
    expect(asked).toContain('serve --mcp --no-daemon');
  });

  it('opens the file that the symbol is in, and no other whose path ends its own', async () => {
    expect((await counted()).opened).toBe('src/a.py');
  });

  it('asks a served session once its index is whole: before that much is refused', async () => {
    const { failed, asked } = await counted();
    expect(failed).toEqual([]);
    const [, agent = [], editor = []] = asked
      .join('\n')
      .split('serve --')
      .map((session) => session.trimEnd().split('\n  '));
    // Two waits, then a question for each of its three tools.
    expect(agent.filter((method) => method === 'tools/call')).toHaveLength(5);
    const waits = editor.flatMap((method, i) => (method === 'ulsp/settle' ? [i] : []));
    expect(waits).toHaveLength(2);
    expect(editor.indexOf('textDocument/didOpen')).toBeGreaterThan(waits[1] ?? Number.NaN);
  });

  it('names the step that left no counts: a process that ends by _Exit writes none', async () => {
    const wrote = (step: string) => [
      expect.stringContaining(`${step}: it ended and wrote no counts`),
    ];
    expect((await counted({ silent: 'serve' })).failed).toEqual(wrote('ulsp serve --mcp'));
    expect((await counted({ silent: 'sync' })).failed).toEqual(wrote('ulsp sync'));
  });

  it('goes on to the next project where one fails: the binary took half an hour to make', async () => {
    const { failed, asked } = await counted({}, ['empty', 'project']);
    expect(failed).toEqual([expect.stringMatching(/^empty: .*nothing is found to ask about$/)]);
    expect(asked.at(-1)).toBe('  exit');
  });

  it('takes nothing for done that failed, though it wrote its counts: 1 is an answer of questions alone', async () => {
    for (const fails of ['init', 'sync', 'symbol'])
      expect((await counted({ fails })).failed).toEqual([
        expect.stringMatching(new RegExp(`^project: ulsp ${fails}\\b.* exited 1: `)),
      ]);
    for (const fails of ['explore', 'path', 'affected'])
      expect({ fails, failed: (await counted({ fails })).failed }).toEqual({ fails, failed: [] });
  });

  it('takes no error of a tool for work: `symbol` answers with one where nothing names the symbol', async () => {
    expect((await counted({ refuses: 'explore' })).failed).toEqual([
      'project: explore {"query":"#abc123"} was answered with an error: problem: explore cannot',
    ]);
    // Whether a symbol can have that name depends on its language.
    expect((await counted({ refuses: 'rename' })).failed).toEqual([]);
  });

  it('ends by itself where the binary hangs: what was counted is lost with a step that is ended', async () => {
    const limits = { patienceMs: 4000, workMs: 60_000 };
    const { failed, counts } = await counted({ hangs: 'map' }, ['hung'], limits);
    expect(failed).toEqual(['hung: ulsp map did not end in 4 s']);
    expect(counts).toBeGreaterThan(5);
  });

  // The step of profile.yml ends with nothing packed: no project may outlast the time for all of them.
  it('is over in time in the middle of a project, whatever it waits for', async () => {
    const late = ', when the 0.025 minutes for all the work were over';
    const limits = { patienceMs: 5000, workMs: 1500 };
    for (const hangs of ['init', 'ulsp/settle']) {
      const { failed, asked } = await counted({ hangs }, ['hung', 'late'], limits);
      expect(failed).toEqual([
        expect.stringMatching(new RegExp(`^hung: .*${late}$`)),
        `late: not begun${late}`,
      ]);
      expect(asked).toEqual([]);
    }
  });
});

describe('the merge of what was counted', () => {
  it('is by the tool of the compiler here, in a checkout that has built nothing', async () => {
    using scratch = scratchDir('ulsp-profile-merge-');
    const { dir } = scratch;
    const script = async (name: string, text: string) => {
      await Bun.write(join(dir, name), `#!/bin/sh\n${text}\n`);
      chmodSync(join(dir, name), 0o755);
      return join(dir, name);
    };
    const profdata = await script('llvm-profdata', 'echo "$MARK $@" > "$3"');
    const compiler = await script(
      'clang++',
      `[ "$1" = -print-prog-name=llvm-profdata ] && echo ${profdata}`,
    );
    const env = { ...process.env, CXX: compiler, MARK: 'merged:' };
    const tool = { path: await profdataOf(env), env };
    expect(new TextDecoder().decode(await merged(dir, true, tool))).toBe(
      `merged: merge -o ${dir}/profdata ${dir}/counts\n`,
    );
    await expect(profdataOf({ ...env, CXX: await script('gcc', 'exit 4') })).rejects.toThrow(
      '`$CXX -print-prog-name=llvm-profdata` exited 4',
    );
  });
});

describe('the packed profile', () => {
  it('is the same bytes for the same counts, and says nothing of who packed it', () => {
    const content = new Uint8Array(1000).fill(7);
    const tar = tarOf('linux.profdata', content);
    expect(tar.length % 512).toBe(0);
    const field = (at: number, length: number) =>
      new TextDecoder().decode(tar.subarray(at, at + length)).replace(/\0.*$/s, '');
    expect([field(0, 100), field(108, 7), field(124, 11), field(136, 11)]).toEqual([
      'linux.profdata',
      '0000000',
      '00000001750',
      '00000000000',
    ]);
    // The owner's name and the group's.
    expect([field(265, 32), field(297, 32)]).toEqual(['', '']);
    expect(packed('linux.profdata', content)).toEqual(packed('linux.profdata', content));
  });
});

/** profile.yml, which makes one of each system. */
describe('profile.yml', async () => {
  const read = async (file: string) =>
    Bun.YAML.parse(await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text()) as {
      on: Record<string, { branches?: string[] }>;
      permissions: Record<string, string>;
      env: Record<string, string>;
      jobs: Record<
        string,
        {
          'runs-on': string;
          'timeout-minutes'?: number;
          env?: Record<string, string>;
          strategy?: { 'fail-fast': boolean; matrix: { include: Array<Record<string, string>> } };
          steps: Array<{
            id?: string;
            if?: string;
            run?: string;
            uses?: string;
            with?: Record<string, string>;
            'timeout-minutes'?: number;
          }>;
        }
      >;
    };
  const profile = await read('profile.yml');
  const build = await read('release-build.yml');
  const { take } = profile.jobs;
  const text = await Bun.file(`${REPO_ROOT}/.github/workflows/profile.yml`).text();

  it('is started by a push of its own branches, before it is on main, and holds nothing', () => {
    expect(profile.on).toEqual({ push: { branches: ['profile/**'] } });
    expect(profile.permissions).toEqual({ contents: 'read' });
    expect(text).not.toMatch(/secrets\.|github\.token|actions\/cache/);
  });

  it('makes one for each system that has one, on the runner that builds its release', async () => {
    const { profiledSystems } = await import('./native-build.ts');
    const cells = take?.strategy?.matrix.include ?? [];
    expect(cells.map(({ system }) => system)).toEqual(await profiledSystems());
    // One that fails leaves the others theirs.
    expect(take?.strategy?.['fail-fast']).toBe(false);
    const released = Object.values(build.jobs).flatMap((job) => job.strategy?.matrix.include ?? []);
    for (const { system = '', runner } of cells)
      expect(released.find(({ target }) => target?.startsWith(system))?.runner).toBe(
        runner as string,
      );
  });

  it('builds what counts by the recipe of the release, with its sources at the same paths', () => {
    // The path of its file is in the name of a static function.
    expect(profile.env.CPM_SOURCE_CACHE).toBe(build.env.CPM_SOURCE_CACHE as string);
    const native = build.jobs.native?.env?.CPM_SOURCE_CACHE ?? '';
    expect(take?.env?.CPM_SOURCE_CACHE).toBe(
      native.replace("matrix.target == 'windows-x64'", "matrix.system == 'windows'"),
    );
    const runs = (take?.steps ?? []).map(({ run }) => run ?? '');
    const released = (build.jobs.linux?.steps ?? []).map(({ run }) => run ?? '');
    const made =
      'docker buildx build -f docker/release.Dockerfile --build-arg ULSP_COMMIT --output';
    expect(released.some((run) => run.startsWith(made))).toBe(true);
    expect(runs).toContain(
      'docker buildx build -f docker/release.Dockerfile --build-arg ULSP_PROFILE=generate --output type=local,dest=out .',
    );
    for (const target of ['darwin-arm64', 'windows-x64'])
      expect(runs).toContain(
        `bun run scripts/release/native-build.ts --target ${target} --profile generate`,
      );
    expect(runs).toContain('bun run scripts/release/profile.ts');
  });

  it('keeps what was counted when the work fails, and the binary, under a name nobody takes for a profile', () => {
    const steps = take?.steps ?? [];
    const work = steps.find(({ run }) => run === 'bun run scripts/release/profile.ts');
    // A step that hangs ends by its own limit: the job's would cancel what comes after it too.
    expect(work?.['timeout-minutes']).toBeLessThan(take?.['timeout-minutes'] ?? 0);
    // And before that the work is over by itself, with time to fetch what it needs and to pack what it has.
    expect(work?.['timeout-minutes']).toBeGreaterThan(WORK_MS / 60_000 + 20);
    const kept = steps.find((step) => step.with?.name === `unfinished-$\{{ matrix.system }}`);
    expect(kept?.if).toBe(`$\{{ !cancelled() && steps.${work?.id}.outcome == 'failure' }}`);
    const paths = kept?.with?.path?.trim().split('\n').sort();
    const binaries = Object.values(SYSTEMS).map(({ binary }) => binary);
    expect(paths).toEqual([...new Set([UNFINISHED, ...binaries])].sort());
  });
});
