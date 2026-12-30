import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdirSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { count, packed, tarOf } from './profile.ts';

setDefaultTimeout(60_000);

/** An `ulsp` that says what the workload reads, and leaves its counts at the end but where `silent` says. */
const program = (silent: string) => `#!${process.execPath}
import { appendFileSync, writeFileSync } from 'node:fs';
const args = process.argv.slice(2);
appendFileSync(process.cwd() + '.asked', args.join(' ') + '\\n');
const answer = ({ id, method }) => ({
  jsonrpc: '2.0', id,
  result: method === 'tools/list'
    ? { tools: [{ name: 'explore', inputSchema: { type: 'object', properties: { query: { type: 'string' } }, required: ['query'] } }] }
    : method === 'textDocument/documentSymbol'
      ? [{ selectionRange: { start: { line: 0, character: 4 } } }]
      : {},
});
const note = (said) => { if (said.method) appendFileSync(process.cwd() + '.asked', '  ' + said.method + '\\n'); };
if (args[0] === 'search') console.log('{"handles":["#abc123","#abc124"]}');
if (args[0] === 'symbol') console.log('f  #abc123  src/a.py:1');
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
      if (said.id === undefined) continue;
      const body = JSON.stringify(answer(said));
      process.stdout.write('Content-Length: ' + body.length + '\\r\\n\\r\\n' + body);
    }
  }
}
if (args[0] !== '${silent}') writeFileSync(process.env.LLVM_PROFILE_FILE.replace('%p', process.pid), 'counts');
`;

/** Counts it at work in one project of fifty files. */
async function counted(silent = '') {
  using scratch = scratchDir('ulsp-profile-test-');
  const { dir } = scratch;
  const binary = join(dir, 'ulsp.mjs');
  await Bun.write(binary, program(silent));
  chmodSync(binary, 0o755);
  const project = join(dir, 'project');
  for (let i = 10; i < 60; i++) await Bun.write(join(project, `src/${i}.py`), 'x = 1');
  await Bun.write(join(project, 'src/a.py'), 'def f(): pass\n');
  mkdirSync(join(dir, 'work'));
  await count(binary, [project], join(dir, 'work'));
  return {
    asked: (await Bun.file(`${project}.asked`).text()).trimEnd().split('\n'),
    counts: readdirSync(join(dir, 'work/counts')).length,
    edited: await Bun.file(join(project, 'src/49.py')).text(),
  };
}

describe('the work that a profile is taken from', () => {
  it('indexes, asks, edits, syncs, and ends a session of each protocol', async () => {
    const { asked, counts, edited } = await counted();
    const steps = asked.filter((line) => !line.startsWith('  ')).map((line) => line.split(' ')[0]);
    expect(steps).toEqual([
      ...['init', 'explore', 'search'],
      ...['symbol', 'relations', 'impact', 'symbol', 'relations', 'impact'],
      ...['path', 'map', 'sync', 'affected', 'symbol', 'serve', 'serve'],
    ]);
    expect(counts).toBe(steps.length);
    expect(edited).toBe('x = 1\n');
    expect(asked).toContain('  tools/call');
    expect(asked.slice(-2)).toEqual(['  shutdown', '  exit']);
    expect(asked).toContain('serve --mcp --no-daemon');
  });

  it('is red at the step that left no counts: a process that ends by _Exit writes none', async () => {
    await expect(counted('serve')).rejects.toThrow(
      'ulsp serve --mcp: it ended and wrote no counts',
    );
    await expect(counted('sync')).rejects.toThrow('ulsp sync: it ended and wrote no counts');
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
          env?: Record<string, string>;
          strategy?: { 'fail-fast': boolean; matrix: { include: Array<Record<string, string>> } };
          steps: Array<{ if?: string; run?: string; uses?: string; with?: Record<string, string> }>;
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
});
