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

/**
 * Every crash in `text`: a crash file's own, or the code blocks of a report. A
 * frame is read only inside a record's `frames:` block, which ends at `end`, at a
 * Markdown fence or at any other line: an indented address in the notes around a
 * crash is not one of its frames.
 */
export function parseCrashes(text: string): Crash[] {
  const crashes: Crash[] = [];
  let current: Crash | undefined;
  let inFrames = false;
  for (const raw of text.split(/\r?\n/)) {
    const frame = /^ {2}(0x[0-9a-f]+|outside)$/.exec(raw);
    if (inFrames && current && frame) {
      current.frames.push(frame[1] === 'outside' ? null : (frame[1] as string));
      continue;
    }
    inFrames = false;
    const field = /^(\w+): (.*)$/.exec(raw);
    if (field?.[1] === 'version') {
      current = { fields: {}, frames: [] };
      crashes.push(current);
    }
    if (current && field) current.fields[field[1] as string] ??= field[2] as string;
    if (current && raw === 'frames:') inFrames = true;
    // A record ends with its own `end` or its code block: what follows is not its.
    if (raw === 'end' || raw.startsWith('```')) current = undefined;
  }
  return crashes.filter((crash) => crash.frames.length > 0);
}

/** The field, when it has the one shape it may have. */
function checked(crash: Crash, name: string, shape: RegExp): string {
  const value = crash.fields[name] ?? '';
  if (!shape.test(value)) {
    throw new Error(
      `the crash has no usable ${name} ('${value}'): it cannot be matched to a build`,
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
  const version = checked(crash, 'version', /^\d+\.\d+\.\d+$/);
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
        `   crash:   ${build} (${version}, ${platform}, commit ${crash.fields.commit ?? 'unknown'})\n` +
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
  ];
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
      fail((error as Error).message);
      failed = true;
    }
  }
  process.exit(failed ? 1 : 0);
}
