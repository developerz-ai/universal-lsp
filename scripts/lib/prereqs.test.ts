import { describe, expect, it } from 'bun:test';

import type { RunResult } from './cmd.ts';
import { REPO_ROOT } from './git.ts';
import {
  clangFormatMismatch,
  installMissing,
  missingRequired,
  PINNED_CLANG_FORMAT,
  prereqs,
  resolveClangFormat,
  resolveSymbolizer,
  type Shell,
} from './prereqs.ts';

/**
 * A box with exactly `bins` on PATH, where `sudo -n true` exits `sudoCode` and
 * `apt-get update` exits `updateCode`.
 */
function box(bins: string[], sudoCode = 0, updateCode = 0) {
  const ran: string[][] = [];
  const ok: RunResult = { code: 0, stdout: '', stderr: '' };
  const which = (bin: string) => (bins.includes(bin) ? `/fake/bin/${bin}` : null);
  return {
    ran,
    which,
    has: async (bin) => which(bin) !== null,
    run: async (argv) => {
      ran.push(argv);
      const cmd = argv.join(' ');
      if (cmd === 'sudo -n true') return { ...ok, code: sudoCode };
      if (cmd.includes('apt-get update'))
        return { ...ok, code: updateCode, stderr: 'E: Failed to fetch' };
      return ok;
    },
    runOrThrow: async (argv) => {
      ran.push(argv);
      // The real runOrThrow exits setup on a non-zero code.
      if (argv.includes('update') && updateCode !== 0) throw new Error(`exited ${updateCode}`);
    },
  } satisfies Shell & { ran: string[][]; which: typeof which };
}

const installs = (sh: { ran: string[][] }) => sh.ran.filter((a) => a.includes('apt-get'));

it('CONTRIBUTING.md lists what setup requires', async () => {
  const text = await Bun.file(`${REPO_ROOT}/CONTRIBUTING.md`).text();
  const table = text.slice(text.indexOf('## Prerequisites'), text.indexOf('## Getting started'));
  for (const { bin } of prereqs().filter(({ required }) => required))
    expect({ bin, listed: table.toLowerCase().includes(bin) }).toEqual({ bin, listed: true });
});

describe('installMissing', () => {
  const missing = prereqs().filter((p) => p.bin === 'cmake' || p.bin === PINNED_CLANG_FORMAT);

  it('installs the missing required packages on a passwordless-sudo apt box', async () => {
    const sh = box(['apt-get', 'sudo']);
    expect(await installMissing(missing, sh)).toEqual(['cmake', 'clang-format-18']);
    expect(installs(sh).at(-1)?.slice(-2)).toEqual(['cmake', 'clang-format-18']);
  });

  it('still installs when apt-get update could not refresh every index', async () => {
    // A mirror that drops one Packages.xz makes `apt-get update` exit 100 (measured on a
    // fleet box, 2026-11-10); the lists already on disk still resolve the packages.
    const sh = box(['apt-get', 'sudo'], 0, 100);
    expect(await installMissing(missing, sh)).toEqual(['cmake', 'clang-format-18']);
    expect(installs(sh).at(-1)?.slice(-2)).toEqual(['cmake', 'clang-format-18']);
  });

  it('installs nothing when sudo would prompt for a password', async () => {
    // A laptop: setup must not hang on a prompt or install behind the user's back.
    const sh = box(['apt-get', 'sudo'], 1);
    expect(await installMissing(missing, sh)).toEqual([]);
    expect(installs(sh)).toEqual([]);
  });

  it('installs nothing without apt-get or sudo', async () => {
    for (const bins of [['sudo'], ['apt-get']]) {
      const sh = box(bins);
      expect(await installMissing(missing, sh)).toEqual([]);
      expect(sh.ran).toEqual([]);
    }
  });

  it('runs nothing when nothing is missing', async () => {
    const sh = box(['apt-get', 'sudo']);
    expect(await installMissing([], sh)).toEqual([]);
    expect(sh.ran).toEqual([]);
  });
});

describe('missingRequired', () => {
  it('names only the required tools that are absent', async () => {
    const all = prereqs();
    const present = all.filter((p) => p.bin !== 'git').map((p) => p.bin);
    const missing = await missingRequired(all, box(present));
    expect(missing.map((p) => p.bin)).toEqual(['git']);
  });

  it('never installs an optional tool', async () => {
    const missing = await missingRequired(prereqs(), box([]));
    expect(missing.every((p) => p.required)).toBe(true);
    expect(missing.map((p) => p.bin)).not.toContain('ccache');
  });
});

describe('the clang-format prerequisite', () => {
  it('is the pinned binary, installed from the pinned package', () => {
    const p = prereqs().find((x) => x.why === 'the format gate');
    expect(p).toMatchObject({ bin: 'clang-format-18', apt: 'clang-format-18', required: true });
  });

  it('checks the binary the probe resolved, still installed from the pinned package', () => {
    const p = prereqs('clang-format').find((x) => x.why === 'the format gate');
    expect(p).toMatchObject({ bin: 'clang-format', apt: 'clang-format-18' });
  });

  it('accepts the pinned major', () => {
    expect(clangFormatMismatch('Ubuntu clang-format version 18.1.3 (1ubuntu1)')).toBeNull();
  });

  it('refuses another major with the fix, as the format gate would', () => {
    // Ubuntu 22.04's `clang-format` package is 14: present, but format.ts exits 1 on it.
    const why = clangFormatMismatch('Ubuntu clang-format version 14.0.0-1ubuntu1.1');
    expect(why).toContain('is version 14');
    expect(why).toContain('sudo apt install clang-format-18');
  });
});

describe('the clang prerequisite', () => {
  it('is required, installed from the apt package that provides clang++', () => {
    const p = prereqs().find((x) => x.bin === 'clang++');
    expect(p).toMatchObject({ bin: 'clang++', apt: 'clang', required: true });
  });

  it('makes setup install clang when clang++ is absent', async () => {
    // The asan preset pins CMAKE_CXX_COMPILER=clang++; setup must not leave a box
    // without it, or cmake configure fails with 'compiler not found in the PATH'.
    const present = prereqs()
      .map((p) => p.bin)
      .filter((bin) => bin !== 'clang++');
    const missing = await missingRequired(prereqs(), box(present));
    expect(missing.map((p) => p.bin)).toEqual(['clang++']);
    expect(await installMissing(missing, box(['apt-get', 'sudo']))).toEqual(['clang']);
  });

  it('requires clang when only clang++ is present', async () => {
    const present = prereqs()
      .map((p) => p.bin)
      .filter((bin) => bin !== 'clang');
    const missing = await missingRequired(prereqs(), box(present));
    expect(missing.map((p) => p.bin)).toEqual(['clang']);
    expect(await installMissing(missing, box(['apt-get', 'sudo']))).toEqual(['clang']);
  });

  it('installs the shared package only once when both drivers are absent', async () => {
    const missing = await missingRequired(prereqs(), box([]));
    expect(
      (await installMissing(missing, box(['apt-get', 'sudo']))).filter((p) => p === 'clang'),
    ).toEqual(['clang']);
  });
});

describe('the LLVM symbolizer prerequisite', () => {
  const candidates = [
    'llvm-symbolizer',
    'llvm-symbolizer-22',
    'llvm-symbolizer-21',
    'llvm-symbolizer-20',
    'llvm-symbolizer-19',
    'llvm-symbolizer-18',
  ];
  const linux = (symbolizer?: string) => prereqs(PINNED_CLANG_FORMAT, symbolizer, 'linux');
  const otherTools = linux()
    .map((p) => p.bin)
    .filter((bin) => bin !== 'llvm-symbolizer-18');

  it('checks the supported names in order and stops at the first match', async () => {
    for (const [index, bin] of candidates.entries()) {
      const sh = box([...otherTools, ...candidates.slice(index), 'apt-get', 'sudo']);
      const probed: string[] = [];
      const resolved = resolveSymbolizer((name) => {
        probed.push(name);
        return sh.which(name);
      });
      expect(resolved).toBe(bin);
      expect(probed).toEqual(candidates.slice(0, index + 1));
      expect(await installMissing(await missingRequired(linux(resolved), sh), sh)).toEqual([]);
      expect(sh.ran).toEqual([]);
    }
  });

  it('requires the Ubuntu fallback only on Linux', async () => {
    const sh = box([...otherTools, 'llvm-symbolizer-17', 'apt-get', 'sudo']);
    const resolved = resolveSymbolizer(sh.which);
    expect(resolved).toBeUndefined();
    expect(await missingRequired(prereqs(PINNED_CLANG_FORMAT, resolved, 'darwin'), sh)).toEqual([]);

    const missing = await missingRequired(linux(resolved), sh);
    expect(missing).toEqual([
      expect.objectContaining({ bin: 'llvm-symbolizer-18', apt: 'llvm-18', required: true }),
    ]);
    expect(await installMissing(missing, sh)).toEqual(['llvm-18']);
    const commands = installs(sh).filter((argv) => argv.includes('install'));
    expect(commands).toHaveLength(1);
    expect(commands[0]?.filter((arg) => arg === 'llvm-18')).toEqual(['llvm-18']);
  });
});

describe('resolveClangFormat', () => {
  /** A PATH where each named binary reports the given major; `probed` records lookup order. */
  function path(majors: Record<string, number>) {
    const probed: string[] = [];
    return {
      probed,
      has: async (bin: string) => {
        probed.push(bin);
        return bin in majors;
      },
      run: async (argv: string[]): Promise<RunResult> => ({
        code: 0,
        stdout: `Ubuntu clang-format version ${majors[argv[0] ?? '']}.1.8\n`,
        stderr: '',
      }),
    };
  }

  it('picks clang-format-18 first, on a box whose default clang-format is 22', async () => {
    const sh = path({ 'clang-format-18': 18, 'clang-format': 22, '/opt/cf': 18 });
    expect((await resolveClangFormat('/opt/cf', sh)).bin).toBe('clang-format-18');
    expect(sh.probed).toEqual(['clang-format-18']);
  });

  it('falls back to $CLANG_FORMAT, then to bare clang-format, in that order', async () => {
    const sh = path({ 'clang-format': 18, '/opt/cf': 18 });
    expect((await resolveClangFormat('/opt/cf', sh)).bin).toBe('/opt/cf');
    expect(sh.probed).toEqual(['clang-format-18', '/opt/cf']);

    const bare = path({ 'clang-format': 18 });
    expect((await resolveClangFormat('/opt/cf', bare)).bin).toBe('clang-format');
    expect(bare.probed).toEqual(['clang-format-18', '/opt/cf', 'clang-format']);
  });

  it('skips an unset $CLANG_FORMAT', async () => {
    for (const unset of [undefined, '']) {
      const sh = path({ 'clang-format': 18 });
      expect((await resolveClangFormat(unset, sh)).bin).toBe('clang-format');
      expect(sh.probed).toEqual(['clang-format-18', 'clang-format']);
    }
  });

  it('skips a candidate of another major instead of formatting with it', async () => {
    const sh = path({ '/opt/cf': 22, 'clang-format': 18 });
    expect((await resolveClangFormat('/opt/cf', sh)).bin).toBe('clang-format');
  });

  it('resolves nothing and says why per candidate when no binary is the pinned major', async () => {
    const probe = await resolveClangFormat(undefined, path({ 'clang-format': 22 }));
    expect(probe.bin).toBeNull();
    expect(probe.rejected).toEqual([
      'clang-format-18: not on PATH',
      expect.stringContaining('clang-format: is version 22'),
    ]);
  });
});
