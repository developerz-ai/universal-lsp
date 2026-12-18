#!/usr/bin/env bun
/**
 * The functions, files and lines of a crash somebody reported.
 *
 *   bun run scripts/symbolize.ts ulsp-report-20261216-213000.md
 *   bun run scripts/symbolize.ts crash-1797456600-4242.txt --debug out/ulsp.debug
 *
 * Takes what `ulsp report` wrote, a crash file, or an issue's text saved to a file.
 * The symbols come from the release the crash names (`ulsp-<platform>-debug.tar.gz`,
 * kept under .cache/symbols/) or from `--debug`: a symbols file, a directory or an
 * archive. Addresses read against another build's symbols give a believable, wrong
 * stack, so a build id that does not match is refused.
 *
 * The input was written by a stranger: a value goes into a URL, a path or a command
 * only after it matched the one shape it may have. docs/engine/crash-reports.md.
 */
import { existsSync, mkdirSync, renameSync, statSync } from 'node:fs';
import { join, resolve } from 'node:path';

import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail } from './lib/log.ts';
import { scratchDir } from './lib/scratch.ts';
import { buildId, findSymbols } from './lib/symbols.ts';
import { TARGETS } from './release/package.ts';

const RELEASES = 'https://github.com/developerz-ai/universal-lsp/releases/download';

export interface Crash {
  fields: Record<string, string>;
  /** Hex addresses in the executable, or null for a frame outside it. Innermost first. */
  frames: (string | null)[];
}

/** What engine/src/crash/record.hpp writes at most: frames, and digits a frame. */
const MAX_FRAMES = 64;

/**
 * `text` safe to print: every control character (C0, DEL, C1) and every bidi
 * control written as an escape. A crash report is a stranger's text; a field that
 * reaches the terminal must not be able to drive it.
 */
export function inert(text: string): string {
  const BIDI = [0x061c, 0x200e, 0x200f, 0x202a, 0x202b, 0x202c, 0x202d, 0x202e];
  let out = '';
  for (const c of text) {
    const code = c.codePointAt(0) as number;
    const control = code < 0x20 || (code >= 0x7f && code <= 0x9f);
    if (control) out += `\\x${code.toString(16).padStart(2, '0')}`;
    else if (BIDI.includes(code) || (code >= 0x2066 && code <= 0x2069)) {
      out += `\\u${code.toString(16).padStart(4, '0')}`;
    } else out += c;
  }
  return out;
}

/** One record's lines, after its first: fields up to `frames:`, then frames up to `end`. */
function parseRecord(lines: string[]): Crash {
  const crash: Crash = { fields: {}, frames: [] };
  let inFrames = false;
  for (const raw of lines) {
    if (inFrames) {
      // At most 16 digits: an address, and an argument llvm-symbolizer can be given.
      const frame = /^ {2}(0x[0-9a-f]{1,16}|outside)$/.exec(raw);
      if (!frame) break; // `end`, or anything else: the record is over
      if (crash.frames.length < MAX_FRAMES) {
        crash.frames.push(frame[1] === 'outside' ? null : (frame[1] as string));
      }
      continue;
    }
    if (raw === 'frames:') {
      inFrames = true;
      continue;
    }
    const field = /^(\w+): (.*)$/.exec(raw);
    if (field) crash.fields[field[1] as string] ??= field[2] as string;
  }
  return crash;
}

/**
 * Every crash in `text`. A crash file (its first line `ulsp crash 1`) is one
 * record. Anything else is Markdown, a report or an issue: a crash is a fenced
 * block under a heading that starts with "Crash" (`## Crashes`, the issue form's
 * `### Crash, if there was one`), so a sample in another section is not one.
 */
export function parseCrashes(text: string): Crash[] {
  const lines = text.split(/\r?\n/);
  if (lines[0] === 'ulsp crash 1') {
    return [parseRecord(lines.slice(1))].filter((crash) => crash.frames.length > 0);
  }
  const crashes: Crash[] = [];
  let inSection = false;
  /** The open fence's lines; `inCrash` when it is a crash's. */
  let block: string[] | undefined;
  let inCrash = false;
  for (const raw of lines) {
    if (block) {
      if (!raw.startsWith('```')) {
        block.push(raw);
      } else {
        if (inCrash) crashes.push(parseRecord(block));
        block = undefined;
      }
      continue;
    }
    const heading = /^#{1,6}\s+(.*)$/.exec(raw);
    if (heading) {
      inSection = /^crash/i.test(heading[1] as string);
    } else if (raw.startsWith('```')) {
      block = []; // inside any fence, a `#` line is code, not a heading
      inCrash = inSection;
    }
  }
  return crashes.filter((crash) => crash.frames.length > 0);
}

/** The field, when it has the one shape it may have. */
function checked(crash: Crash, name: string, shape: RegExp): string {
  const value = crash.fields[name] ?? '';
  if (!shape.test(value)) {
    throw new Error(
      `the crash has no usable ${name} ('${inert(value)}'): it cannot be matched to a build`,
    );
  }
  return value;
}

async function unpack(archive: string, into: string): Promise<void> {
  const tar = await run(['tar', '-xzf', resolve(archive), '-C', into]);
  if (tar.code !== 0) throw new Error(`cannot unpack ${archive}: ${tar.stderr.trim()}`);
}

/** The release's symbols for this crash, downloaded once. */
async function released(version: string, platform: string): Promise<string> {
  const dir = join(REPO_ROOT, '.cache/symbols', `${version}-${platform}`);
  if (existsSync(dir)) return dir;
  mkdirSync(join(dir, '..'), { recursive: true });
  using staging = scratchDir('.download-', join(dir, '..'));
  // A PDB is read through the executable it belongs to.
  const names = [
    `ulsp-${platform}-debug`,
    ...(platform === 'windows-x64' ? [`ulsp-${platform}`] : []),
  ];
  for (const name of names) {
    const url = `${RELEASES}/v${version}/${name}.tar.gz`;
    const response = await fetch(url);
    if (!response.ok) {
      throw new Error(
        `${url}: HTTP ${response.status}. A development build has no release: pass its symbols with --debug`,
      );
    }
    const archive = join(staging.dir, `${name}.tar.gz`);
    await Bun.write(archive, response);
    await unpack(archive, staging.dir);
  }
  renameSync(staging.dir, dir);
  return dir;
}

async function symbolizer(): Promise<string> {
  const names = ['llvm-symbolizer', ...[22, 21, 20, 19, 18].map((v) => `llvm-symbolizer-${v}`)];
  for (const name of names) if (Bun.which(name)) return name;
  throw new Error('no llvm-symbolizer on PATH: install LLVM (apt install llvm, brew install llvm)');
}

interface Place {
  FunctionName: string;
  FileName: string;
  Line: number;
}

/** The stack as text: a line per frame, an inlined function above the one it is in. */
async function stack(crash: Crash, symbols: string): Promise<string[]> {
  const known = crash.frames.filter((f): f is string => f !== null);
  const relative = symbols.endsWith('.exe') ? ['--relative-address'] : [];
  const tool = await symbolizer();
  const argv = [tool, `--obj=${symbols}`, ...relative, '--output-style=JSON', ...known];
  // Ubuntu points LLVM at a debuginfod server; our symbols are not there to be asked for.
  const result = await run(argv, REPO_ROOT, { ...process.env, DEBUGINFOD_URLS: '' });
  if (result.code !== 0) throw new Error(`${tool} exited ${result.code}: ${result.stderr.trim()}`);
  const answers = (JSON.parse(result.stdout) as { Symbol?: Place[] }[]).values();
  return crash.frames.flatMap((address, index) => {
    const label = `#${index}`.padEnd(4);
    if (address === null) return [`${label} (outside ulsp)`];
    const places = answers.next().value?.Symbol ?? [];
    if (places.length === 0) return [`${label} ${address} (no symbol)`];
    return places.map((place, depth) => {
      const name = place.FunctionName || '??';
      const at = place.FileName ? `  ${place.FileName.replace(/^.*\/\.\//, '')}:${place.Line}` : '';
      return `${label} ${name}${at}${depth + 1 < places.length ? '  (inlined)' : ''}`;
    });
  });
}

/** The line an engine error was made on, which says what its withheld message was. */
async function thrownLine(crash: Crash): Promise<string[]> {
  const at = /^((?:engine|analysis|daemon|cli)\/[\w/.]+):(\d+)$/.exec(crash.fields.thrown_at ?? '');
  const commit = /^[0-9a-f]{40}$/.exec(crash.fields.commit ?? '');
  if (!at || !commit) return [];
  const file = await run(['git', 'show', `${commit[0]}:${at[1]}`], REPO_ROOT);
  const from = Number(at[2]) - 1;
  const lines = file.code === 0 ? file.stdout.split('\n').slice(from, from + 4) : [];
  return lines.length > 0 ? [`at ${at[0]}:`, ...lines.map((line) => `  | ${line}`)] : [];
}

export async function symbolize(crash: Crash, debug?: string): Promise<string[]> {
  // As engine/src/crash/fields.cpp accepts it: a release, or a prerelease's tag.
  const version = checked(crash, 'version', /^\d+\.\d+\.\d+(?:[-+][a-z0-9.]{1,16})?$/);
  const platform = checked(crash, 'platform', new RegExp(`^(${TARGETS.join('|')})$`));
  const build = checked(crash, 'build', /^[0-9a-f]{16,64}$/);

  using unpacked = scratchDir('ulsp-symbols-');
  let from = debug ?? (await released(version, platform));
  if (debug?.endsWith('.tar.gz')) {
    await unpack(debug, unpacked.dir);
    from = unpacked.dir;
  }
  const symbols = statSync(from).isDirectory() ? findSymbols(from) : from;
  const theirs = buildId(new Uint8Array(await Bun.file(symbols).arrayBuffer()));
  if (theirs !== build) {
    throw new Error(
      `the symbols are of another build, and would name the wrong functions.\n` +
        `   crash:   ${build} (${version}, ${platform}, commit ${inert(crash.fields.commit ?? 'unknown')})\n` +
        `   symbols: ${theirs || 'no build id'} (${symbols})\n` +
        `   Pass the symbols of the crashed build with --debug.`,
    );
  }
  const about = [
    'signal',
    'fault',
    'exception',
    'message',
    'process',
    'verb',
    'thread',
    'request',
    'language',
  ]
    .filter((key) => crash.fields[key])
    .map((key) => `${key}: ${crash.fields[key]}`);
  return [
    `ulsp ${version} ${platform}, build ${build}`,
    ...about,
    ...(await thrownLine(crash)),
    ...(await stack(crash, symbols)),
  ].map(inert);
}

if (import.meta.main) {
  const { args, values } = cli({
    usage: 'bun run scripts/symbolize.ts <report or crash file> [--debug <file|dir|tar.gz>]',
    about: "Print the functions, files and lines of a reported crash from its build's symbols.",
    valued: ['--debug'],
    args: [1, 1],
  });
  const input = args[0] as string;
  const crashes = parseCrashes(await Bun.file(input).text());
  if (crashes.length === 0) {
    fail(`${input} holds no crash with frames`);
    process.exit(1);
  }
  let failed = false;
  for (const crash of crashes) {
    try {
      console.log(`${(await symbolize(crash, values['--debug'])).join('\n')}\n`);
    } catch (error) {
      fail(inert((error as Error).message).replaceAll('\\x0a', '\n'));
      failed = true;
    }
  }
  process.exit(failed ? 1 : 0);
}
