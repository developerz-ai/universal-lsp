import { describe, expect, it } from 'bun:test';
import { existsSync, mkdirSync, readFileSync, rmSync, symlinkSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import { run } from '../../lib/cmd.ts';
import { scratchDir } from '../../lib/scratch.ts';
import { intFlag, parseArgs } from './args.ts';
import { scipGitOverrides } from './checkout.ts';
import { corpusDir, resolveLocal } from './paths.ts';
import { hasGnuTime, parseProcStatus, parseTimeFile, type Timed, timed } from './proc.ts';
import { candidatesFrom, type Picked, pickTop, seedWords } from './sample.ts';
import { argvFor, at, classify, list, num, parseEnvelope, refusals } from './ulsp.ts';
import {
  census,
  copyFiles,
  countLines,
  languageOf,
  listFiles,
  shouldSkipDir,
  snapshotIdentity,
  snapshotTree,
} from './workspace.ts';

const T = (o: Partial<Timed>): Timed => ({
  argv: [],
  code: 0,
  signal: null,
  stdout: '',
  stderr: '',
  ms: 5,
  rssKib: null,
  cpuMs: null,
  timedOut: false,
  ...o,
});

it('ends a hanging command at its deadline, not only the GNU time around it', async () => {
  using scratch = scratchDir('ulsp-timed-');
  const pid = join(scratch.dir, 'pid');
  const hang = 'sleep 300 & echo $! > "$1"; wait'; // It keeps the output open.
  const hung = await timed(['sh', '-c', hang, 'sh', pid], {
    scratch: scratch.dir,
    timeoutMs: 1000,
  });
  expect(hung).toMatchObject({ timedOut: true, signal: 'SIGKILL' });
  const state = Bun.spawnSync(['ps', '-o', 'stat=', '-p', readFileSync(pid, 'utf8').trim()]);
  expect(state.stdout.toString()).not.toMatch(/^[^Z]/);
}, 20_000);

it('measures a command where GNU time is, and runs it where it is not', async () => {
  using scratch = scratchDir('ulsp-timed-');
  const done = await timed([process.execPath, '-e', 'console.log(1)'], { scratch: scratch.dir });
  expect(done).toMatchObject({ code: 0, stdout: '1\n', stderr: '' });
  expect([done.rssKib !== null, done.cpuMs !== null]).toEqual([hasGnuTime(), hasGnuTime()]);
  if (process.platform === 'linux') expect(hasGnuTime()).toBe(existsSync('/usr/bin/time'));
});

describe('GNU time side file', () => {
  it('reads RSS and the exit, and a signal note', () => {
    expect(parseTimeFile('4096 0 1.25 0.50\n')).toEqual({
      rssKib: 4096,
      cpuMs: 1750,
      signal: null,
    });
    expect(parseTimeFile('Command exited with non-zero status 3\n1808 3 0.00 0.01\n')).toEqual({
      rssKib: 1808,
      cpuMs: 10,
      signal: null,
    });
    expect(parseTimeFile('Command terminated by signal 11\n1672 0 0.00 0.00\n')).toEqual({
      rssKib: 1672,
      cpuMs: 0,
      signal: 'SIG11',
    });
    expect(parseTimeFile('')).toEqual({ rssKib: null, cpuMs: null, signal: null });
    expect([hasGnuTime('darwin'), hasGnuTime('win32')]).toEqual([false, false]);
  });
});

describe('/proc status', () => {
  it('reads VmRSS and RssAnon', () => {
    const text = 'Name:\tulsp\nVmRSS:\t  245760 kB\nRssAnon:\t  204800 kB\nRssFile:\t   40960 kB\n';
    expect(parseProcStatus(text)).toEqual({ rssKib: 245760, anonKib: 204800 });
  });

  it('is null when a field is missing (a kernel thread, another OS)', () => {
    expect(parseProcStatus('Name:\tkthreadd\nVmRSS:\t 0 kB\n')).toBeNull();
  });
});

describe('envelope classification', () => {
  const ok = '{"status":"ok","summary":"s","data":{},"next":[]}';
  it('accepts a matching status/exit pair', () => {
    expect(classify(T({ stdout: ok }), parseEnvelope(ok), ['ok'])).toBeNull();
  });
  it('flags crashes, timeouts, non-JSON and exit/status drift', () => {
    expect(classify(T({ signal: 'SIG11' }), null, ['ok'])).toContain('crashed');
    expect(classify(T({ timedOut: true }), null, ['ok'])).toContain('timed out');
    expect(classify(T({ stdout: 'usage: ...' }), parseEnvelope('usage: ...'), ['ok'])).toContain(
      'not a --json envelope',
    );
    expect(classify(T({ code: 3, stdout: ok }), parseEnvelope(ok), ['ok'])).toContain('exit 3');
    const err = '{"status":"error","summary":"boom","data":{},"next":[]}';
    expect(classify(T({ code: 4 }), parseEnvelope(err), ['ok', 'error'])).toContain('internal');
    const f = '{"status":"false","summary":"no path","data":{},"next":[]}';
    expect(classify(T({ code: 1 }), parseEnvelope(f), ['ok'])).toContain('unexpected');
    expect(classify(T({ code: 1 }), parseEnvelope(f), ['ok', 'false'])).toBeNull();
  });
  it('flags an answer that every file was resolved again for, as this version says it and 1.4', () => {
    const why = 'cached resolutions unusable, re-resolving every file: x';
    for (const data of [{ resolved_anew: why }, { problems: ['a file cut short', why] }]) {
      const text = JSON.stringify({ status: 'ok', summary: 's', data, next: [] });
      expect(classify(T({ stdout: text }), parseEnvelope(text), ['ok'])).toBe(why);
    }
    const fine = '{"status":"ok","summary":"s","data":{"problems":["p"],"resolved_anew":""}}';
    expect(classify(T({ stdout: fine }), parseEnvelope(fine), ['ok'])).toBeNull();
  });
  it('finds the same in the lines of a log', () => {
    const log = 'info ready\nerror [/r] cached resolutions unusable, re-resolving: y\ninfo bye\n';
    expect(refusals(log)).toEqual(['error [/r] cached resolutions unusable, re-resolving: y']);
    expect(refusals('')).toEqual([]);
  });
  it('places the workspace by verb family', () => {
    const c = { bin: 'u', root: '/r' };
    expect(argvFor(c, 'init', ['--no-marker'])).toEqual([
      'u',
      'init',
      '--json',
      '--no-marker',
      '/r',
    ]);
    expect(argvFor(c, 'search', ['x'])).toEqual(['u', 'search', '--json', '--root', '/r', 'x']);
  });
  it('reads nested data without throwing', () => {
    const d = { index: { files: 3, hits: [{ a: 1 }] } };
    expect(num(at(d, 'index', 'files'))).toBe(3);
    expect(at(d, 'index', 'nope', 'x')).toBeUndefined();
    expect(list(at(d, 'index', 'hits'))).toHaveLength(1);
    expect(list(at(d, 'index', 'files'))).toEqual([]);
  });
});

describe('sampling', () => {
  it('seeds from frequent file-name words, skipping generic ones', () => {
    const files = [
      'src/session_store.py',
      'src/session.py',
      'lib/SessionManager.ts',
      'src/index.ts',
      'README.md',
      'src/router.go',
    ];
    expect(seedWords(files, 2)).toEqual(['session', expect.any(String)]);
    expect(seedWords(files, 10)).not.toContain('index');
    expect(seedWords(['docs/session.md'], 3)).toEqual([]);
  });
  it('keeps symbol kinds, dedupes, caps', () => {
    const hits = [
      [
        { handle: '#a', kind: 'function' },
        { handle: '#f', kind: 'file' },
        { handle: '#b', kind: 'class' },
      ],
      [
        { handle: '#a', kind: 'function' },
        { handle: '#c', kind: 'method' },
      ],
    ];
    expect(candidatesFrom(hits, 10)).toEqual(['#a', '#b', '#c']);
    expect(candidatesFrom(hits, 2)).toEqual(['#a', '#b']);
  });
  it('ranks by PageRank, then incoming', () => {
    const p = (handle: string, pagerank: number, incoming: number): Picked => ({
      handle,
      name: handle,
      path: 'x',
      kind: 'function',
      line: 1,
      pagerank,
      incoming,
      outgoing: 0,
    });
    const top = pickTop([p('#a', 0.1, 1), p('#b', 0.3, 0), p('#c', 0.1, 9), p('#b', 0.3, 0)], 2);
    expect(top.map((x) => x.handle)).toEqual(['#b', '#c']);
  });
});

describe('workspace', () => {
  it('keeps independently copied eval arms on the same captured source bytes', async () => {
    const root = scratchDir('qa-arm-snapshot-').dir;
    try {
      const live = join(root, 'live');
      mkdirSync(live);
      writeFileSync(join(live, 'source.py'), 'before');
      const source = await snapshotTree(live, join(root, 'source'));
      const first = join(root, 'first');
      copyFiles(source.root, source.files, first);
      writeFileSync(join(live, 'source.py'), 'edited');
      writeFileSync(join(first, 'source.py'), 'changed by arm');
      const second = join(root, 'second');
      copyFiles(source.root, source.files, second);
      expect(await Bun.file(join(second, 'source.py')).text()).toBe('before');
      const identity = await snapshotIdentity(source.root, source.files);
      expect(await snapshotIdentity(second, source.files)).toBe(identity);
      expect(await snapshotIdentity(live, source.files)).not.toBe(identity);
      expect(await snapshotIdentity(first, source.files)).not.toBe(identity);
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });

  // Zod tracks packages/zod/package.json and its .gitignore names it: in a copy that was no
  // checkout, ulsp and CodeGraph both went without the file that says where `zod/v4` is.
  it('copies a checkout as one, with what it tracks in spite of its .gitignore', async () => {
    using scratch = scratchDir('ulsp-checkout-');
    const live = join(scratch.dir, 'live');
    mkdirSync(live);
    writeFileSync(join(live, '.gitignore'), 'package.json\nleft.ts\n');
    for (const name of ['package.json', 'left.ts', 'main.ts']) writeFileSync(join(live, name), '');
    const git = (cwd: string, ...args: string[]) =>
      run(['git', ...args], cwd, { ...process.env, ...scipGitOverrides(process.env) });
    await git(live, 'init', '-q');
    await git(live, 'add', '-f', '.gitignore', 'package.json', 'main.ts');
    const copy = await snapshotTree(live, join(scratch.dir, 'copy'));
    expect((await git(copy.root, 'ls-files')).stdout).toBe('.gitignore\nmain.ts\npackage.json\n');
    const plain = await snapshotTree(copy.root, join(scratch.dir, 'plain'));
    expect(plain.files.sort()).toEqual(['.gitignore', 'main.ts', 'package.json']);
  });

  // git lists it until the deletion is staged, and whoever reads what is listed ends with ENOENT.
  it('lists no file that is gone, and nothing that is none', async () => {
    using scratch = scratchDir('ulsp-gone-');
    const git = (...args: string[]) =>
      run(['git', ...args], scratch.dir, { ...process.env, ...scipGitOverrides(process.env) });
    await git('init', '-q');
    mkdirSync(join(scratch.dir, 'dir.ts'));
    symlinkSync('dir.ts', join(scratch.dir, 'link.ts'));
    mkdirSync(join(scratch.dir, 'was'));
    for (const name of ['gone.ts', 'here.ts', 'was/a.ts'])
      writeFileSync(join(scratch.dir, name), 'x\n');
    await git('add', '-A');
    for (const name of ['gone.ts', 'was']) rmSync(join(scratch.dir, name), { recursive: true });
    writeFileSync(join(scratch.dir, 'was'), 'now a file\n');
    expect((await git('ls-files')).stdout).toBe('gone.ts\nhere.ts\nlink.ts\nwas/a.ts\n');
    expect((await listFiles(scratch.dir)).sort()).toEqual(['here.ts', 'was']);
  });

  it('labels languages and counts lines', () => {
    expect(languageOf('a/b.d.ts')).toBe('typescript');
    expect(languageOf('x.RS')).toBe('rust');
    expect(languageOf('Makefile')).toBeNull();
    expect(countLines('')).toBe(0);
    expect(countLines('a')).toBe(1);
    expect(countLines('a\nb\n')).toBe(2);
    expect(countLines('a\r\nb')).toBe(2);
    expect(shouldSkipDir('node_modules')).toBe(true);
    expect(shouldSkipDir('src')).toBe(false);
  });
  it('walks a non-git tree without dependency dirs and takes a census', async () => {
    const root = scratchDir('qa-ws-').dir;
    try {
      mkdirSync(join(root, 'src'));
      mkdirSync(join(root, 'node_modules/x'), { recursive: true });
      writeFileSync(join(root, 'src/a.py'), 'x = 1\ny = 2\n');
      writeFileSync(join(root, 'node_modules/x/b.js'), 'z\n');
      writeFileSync(join(root, 'notes.txt'), 'n\n');
      const files = await listFiles(root);
      expect(files).toEqual(['notes.txt', 'src/a.py']);
      expect(census(root, files)).toEqual({ python: { files: 1, loc: 2, bytes: 12 } });
    } finally {
      rmSync(root, { recursive: true, force: true });
    }
  });
});

describe('paths', () => {
  it('places the corpus under the XDG cache unless overridden', () => {
    expect(corpusDir({ XDG_CACHE_HOME: '/c' })).toBe('/c/ulsp-corpus');
    expect(corpusDir({ ULSP_CORPUS_DIR: '/o', XDG_CACHE_HOME: '/c' })).toBe('/o');
    expect(resolveLocal('../sib', '/w/repo')).toBe('/w/sib');
    expect(resolveLocal('/abs', '/w/repo')).toBe('/abs');
  });
});

describe('args', () => {
  it('splits positionals, valued flags and switches', () => {
    const p = parseArgs(['repo', '--symbols', '4', '--dry-run'], ['--symbols'], ['--dry-run']);
    expect(p.positional).toEqual(['repo']);
    expect(intFlag(p, '--symbols', 8)).toBe(4);
    expect(intFlag(p, '--limit', 8)).toBe(8);
    expect(p.switches.has('--dry-run')).toBe(true);
  });
  it('refuses unknown flags, missing values and bad integers', () => {
    expect(() => parseArgs(['--nope'])).toThrow('unknown flag');
    expect(() => parseArgs(['--symbols'], ['--symbols'])).toThrow('needs a value');
    expect(() => intFlag(parseArgs(['--n', '0'], ['--n']), '--n', 1)).toThrow('positive');
  });
});
