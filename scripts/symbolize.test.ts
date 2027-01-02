import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { cpSync, mkdirSync } from 'node:fs';
import { join } from 'node:path';

import { run } from './lib/cmd.ts';
import { scratchDir } from './lib/scratch.ts';
import { buildId } from './lib/symbols.ts';
import { inert, parseCrashes, symbolize } from './symbolize.ts';

// It builds programs: on a new machine the first start of a compiler takes seconds.
setDefaultTimeout(60_000);

const SOURCE = `
__attribute__((noinline)) int crashed_here(volatile int *p) {
  return *p;
}
int main(int argc, char **argv) { return argc > 5 ? crashed_here((int *)argv) : 0; }
`;

async function must(argv: string[], cwd: string): Promise<string> {
  const result = await run(argv, cwd);
  if (result.code !== 0) throw new Error(`${argv.join(' ')}: ${result.stderr}`);
  return result.stdout;
}

/** A program split the way docker/release.Dockerfile splits `ulsp`. */
async function build(dir: string, extra: string[] = []) {
  await Bun.write(join(dir, 'prog.c'), SOURCE);
  const flags = ['-O2', '-g', '-Wl,--build-id=sha1', ...extra];
  await must(['cc', ...flags, 'prog.c', '-o', 'prog'], dir);
  const symbols = await must(['nm', 'prog'], dir);
  const address = /^([0-9a-f]+) \w crashed_here$/m.exec(symbols)?.[1] as string;
  await must(['objcopy', '--only-keep-debug', 'prog', 'ulsp.debug'], dir);
  await must(['strip', '--strip-all', 'prog'], dir);
  return {
    address: `0x${BigInt(`0x${address}`).toString(16)}`,
    id: buildId(new Uint8Array(await Bun.file(join(dir, 'prog')).arrayBuffer())),
    debug: join(dir, 'ulsp.debug'),
  };
}

const crashText = (id: string, address: string) =>
  `ulsp crash 1\nversion: 1.2.3\ncommit: unknown\nbuild: ${id}\nplatform: linux-x64\n` +
  `signal: SIGSEGV (11)\nframes:\n  ${address}\n  outside\nend\n`;

describe.if(process.platform === 'linux')('symbolize', () => {
  it('names the function, file and line of a stripped binary, from its separate symbols', async () => {
    using scratch = scratchDir('symbolize-');
    const built = await build(scratch.dir);
    expect(built.id).toMatch(/^[0-9a-f]{40}$/);
    const [crash] = parseCrashes(crashText(built.id, built.address));
    const lines = await symbolize(crash as never, built.debug);
    expect(lines[0]).toBe(`ulsp 1.2.3 linux-x64, build ${built.id}`);
    expect(lines.at(-2)).toMatch(/^#0 {3}crashed_here {2}.*prog\.c:[23]$/);
    expect(lines.at(-1)).toBe('#1   (outside ulsp)');
  });

  it('reads the symbols out of a release debug archive', async () => {
    using scratch = scratchDir('symbolize-');
    const built = await build(scratch.dir);
    const name = 'ulsp-linux-x64-debug';
    mkdirSync(join(scratch.dir, name));
    cpSync(built.debug, join(scratch.dir, name, 'ulsp.debug'));
    await must(['tar', '-czf', `${name}.tar.gz`, name], scratch.dir);
    const [crash] = parseCrashes(crashText(built.id, built.address));
    const lines = await symbolize(crash as never, join(scratch.dir, `${name}.tar.gz`));
    expect(lines.join('\n')).toContain('crashed_here');
  });

  it('refuses the symbols of another build, naming both', async () => {
    using scratch = scratchDir('symbolize-');
    mkdirSync(join(scratch.dir, 'other'));
    const built = await build(scratch.dir);
    const other = await build(join(scratch.dir, 'other'), ['-DOTHER', '-O1']);
    const [crash] = parseCrashes(crashText(built.id, built.address));
    const refused = symbolize(crash as never, other.debug);
    await expect(refused).rejects.toThrow(/another build/);
    await expect(refused).rejects.toThrow(new RegExp(`${built.id}[^]*${other.id}`));
  });
});

describe('parseCrashes', () => {
  it('finds every crash of a report, and nothing in its other sections', () => {
    const block = crashText('ab'.repeat(20), '0x10')
      .replace('ulsp crash 1\n', '')
      .replace('end\n', '');
    const report = `# ulsp report\n\n## Build\n\n- version: 9.9.9\n\n## Crashes\n\n\`\`\`text\n${block}\`\`\`\n\n\`\`\`text\n${block}\`\`\`\n`;
    const crashes = parseCrashes(report);
    expect(crashes.map((c) => c.fields.version)).toEqual(['1.2.3', '1.2.3']);
    expect(crashes[0]?.frames).toEqual(['0x10', null]);
  });

  it('reads frames only inside a frames: block, up to its end or fence', () => {
    const file = crashText('ab'.repeat(20), '0x10');
    const block = file.replace('ulsp crash 1\n', '').replace('end\n', '');
    for (const text of [
      // A crash file: what follows its `end` is not its.
      `${file}\n## Workspace\n\n  0x20\n`,
      // A report: only the fenced block, not the notes after it.
      `## Crashes\n\n\`\`\`text\n${block}\`\`\`\n\nnotes:\n\n  0x20\n  outside\n`,
      // Before `frames:`, an indented address is not a frame.
      file.replace('platform: linux-x64\n', 'platform: linux-x64\n  0x30\n'),
    ]) {
      expect(parseCrashes(text).map((c) => c.frames)).toEqual([['0x10', null]]);
    }
  });

  it("takes a report's crashes from its Crashes section only", () => {
    const block = crashText('ab'.repeat(20), '0x10')
      .replace('ulsp crash 1\n', '')
      .replace('end\n', '');
    const sample = crashText('cd'.repeat(20), '0x99').replace('ulsp crash 1\n', '');
    const report =
      `# ulsp report\n\n## What happened\n\nIt printed this:\n\n\`\`\`text\n# Crashes\n${sample}\`\`\`\n\n` +
      `## Crashes\n\n\`\`\`text\n${block}\`\`\`\n\n## Logs\n\n\`\`\`text\n${sample}\`\`\`\n`;
    expect(parseCrashes(report).map((c) => c.frames)).toEqual([['0x10', null]]);
    // The issue form's own heading for the field ulsp report fills.
    const issue = `### What happened\n\n\`\`\`text\n${sample}\`\`\`\n\n### Crash, if there was one\n\n\`\`\`text\n${block}\`\`\`\n`;
    expect(parseCrashes(issue).map((c) => c.frames)).toEqual([['0x10', null]]);
  });

  // The text came from a public issue.
  it.each([
    ['version', '1.2.3/../../evil'],
    ['platform', 'linux-x64; rm'],
    ['build', 'unknown'],
  ])('a %s that could not be ours goes into no URL and no command', async (field, value) => {
    const [crash] = parseCrashes(crashText('ab'.repeat(20), '0x10'));
    (crash as { fields: Record<string, string> }).fields[field] = value;
    await expect(symbolize(crash as never)).rejects.toThrow(`no usable ${field}`);
  });
});

/** A PE32+ whose debug directory names a CodeView record, with `RSDS` earlier too. */
function pe(decoy: boolean): Uint8Array {
  const bytes = new Uint8Array(0x400);
  const view = new DataView(bytes.buffer);
  bytes.set([0x4d, 0x5a]); // MZ
  view.setUint32(0x3c, 0x80, true);
  bytes.set([0x50, 0x45, 0, 0], 0x80); // PE\0\0
  view.setUint16(0x86, 1, true); // one section
  view.setUint16(0x94, 240, true); // optional header size
  const optional = 0x98;
  view.setUint16(optional, 0x20b, true); // PE32+
  view.setUint32(optional + 108, 16, true); // data directories
  view.setUint32(optional + 112 + 6 * 8, 0x1000, true); // debug: rva
  view.setUint32(optional + 112 + 6 * 8 + 4, 28, true); // debug: size
  const section = optional + 240;
  view.setUint32(section + 8, 0x200, true);
  view.setUint32(section + 12, 0x1000, true);
  view.setUint32(section + 16, 0x200, true);
  view.setUint32(section + 20, 0x200, true);
  view.setUint32(0x200 + 12, 2, true); // IMAGE_DEBUG_TYPE_CODEVIEW
  view.setUint32(0x200 + 16, 24, true);
  view.setUint32(0x200 + 20, 0x1040, true);
  view.setUint32(0x200 + 24, 0x240, true);
  bytes.set(new TextEncoder().encode('RSDS'), 0x240);
  for (let i = 0; i < 20; i++) bytes[0x244 + i] = 0x10 + i;
  if (decoy) {
    bytes.set(new TextEncoder().encode('RSDS'), 0x1c0);
    bytes.fill(0xee, 0x1c4, 0x1d8);
  }
  return bytes;
}

describe('buildId of a Windows executable', () => {
  const id = Array.from({ length: 20 }, (_, i) => (0x10 + i).toString(16)).join('');

  it("is the CodeView record its debug directory names, not the first 'RSDS'", () => {
    expect(buildId(pe(false))).toBe(id);
    expect(buildId(pe(true))).toBe(id);
  });

  it('is refused when the debug directory points past the file', () => {
    const bytes = pe(false);
    new DataView(bytes.buffer).setUint32(0x200 + 24, 0x3f0, true);
    expect(() => buildId(bytes)).toThrow(/cut short or malformed/);
  });

  it('is empty without a debug directory', () => {
    const bytes = pe(true);
    new DataView(bytes.buffer).setUint32(0x98 + 112 + 6 * 8, 0, true);
    expect(buildId(bytes)).toBe('');
  });
});

describe('a crash from a public issue', () => {
  it('reaches the terminal inert: no control character survives', () => {
    expect(inert('a\x1b[2Jb\x07\u009b\u202e\r')).toBe('a\\x1b[2Jb\\x07\\x9b\\u202e\\x0d');
    expect(inert('plain text: (fine) é')).toBe('plain text: (fine) é');
  });

  it('names a bad field without its control characters', async () => {
    const [crash] = parseCrashes(crashText('ab'.repeat(20), '0x10'));
    (crash as { fields: Record<string, string> }).fields.version = '1.2.3\x1b]0;owned\x07';
    const refused = symbolize(crash as never);
    await expect(refused).rejects.toThrow('\\x1b]0;owned\\x07');
    await expect(refused).rejects.not.toThrow('\x1b');
  });

  it('accepts a prerelease version, as the engine writes it', async () => {
    const [crash] = parseCrashes(crashText('ab'.repeat(20), '0x10'));
    (crash as { fields: Record<string, string> }).fields.version = '1.2.3-beta.1';
    using scratch = scratchDir('symbolize-');
    // Past the version check: the symbols given are what fails.
    await expect(symbolize(crash as never, join(scratch.dir, 'none'))).rejects.toThrow(
      /ENOENT|no such/i,
    );
  });

  it('keeps at most 64 frames of at most 16 digits, as the engine writes them', () => {
    const many = Array.from({ length: 70 }, (_, i) => `  0x${(i + 1).toString(16)}`).join('\n');
    const text = crashText('ab'.repeat(20), '0x10').replace('  0x10\n  outside', many);
    expect(parseCrashes(text)[0]?.frames.length).toBe(64);
    const long = crashText('ab'.repeat(20), '0x10').replace(
      '  0x10\n',
      `  0x${'1'.repeat(17)}\n  0x10\n`,
    );
    expect(parseCrashes(long)).toEqual([]);
  });
});
