import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { importClosure } from '../lib/script-imports.ts';
import { mergeOf } from './profile.ts';
import { countedIn, fitOf, hottest, probeOf, recordsIn } from './profile-fit.ts';

setDefaultTimeout(60_000);

const FIT = 'scripts/release/profile-fit.ts';

/** A profile as `llvm-profdata merge --text` writes it: `[name, hash, ...counts]` a function. */
const text = (...functions: Array<[string, bigint, ...number[]]>) =>
  `# IR level Instrumentation Flag\n:ir\n${functions
    .map(
      ([name, hash, ...counts]) =>
        `${name}\n# Func Hash:\n${hash}\n# Num Counters:\n${counts.length}\n# Counter Values:\n${counts.join('\n')}\n`,
    )
    .join('\n')}`;

/** A function's name as LLVM keeps it. */
const key = (name: string) => new Bun.CryptoHasher('md5').update(name).digest().readBigUInt64LE(0);

describe('a profile, read', () => {
  it('has each function once, with the hashes of all its shapes and what was counted in it', () => {
    const said = text(['_Z1fv', 7n, 3, 4], ['/a.c;g', 18446744073709551615n, 1], ['_Z1fv', 9n, 1]);
    const counted = countedIn(
      // The names an indirect call went to stand among the counts: they are no functions.
      `${said}# Num Value Kinds:\n1\n# ValueKind = IPVK_IndirectCallTarget:\n0\n# NumValueSites:\n1\n1\n_Z1hv:12\n`,
    );
    expect([...counted]).toEqual([
      ['_Z1fv', { hashes: new Set([7n, 9n]), count: 8 }],
      ['/a.c;g', { hashes: new Set([18446744073709551615n]), count: 1 }],
    ]);
    // As it is written on Windows.
    expect(countedIn(said.replaceAll('\n', '\r\n'))).toEqual(countedIn(said));
  });

  it('names the files with the hottest functions of their own, and no parser of a grammar', () => {
    const own = (file: string, functions: number, count: number) =>
      Array.from({ length: functions }, (_, i): [string, bigint, number] => [
        `${file};f${i}`,
        1n,
        count,
      ]);
    const counted = countedIn(
      text(
        ...own('/cold.cpp', 4, 1),
        ...own('/hot.cpp', 5, 100),
        // One function, or two, and a minute to compile.
        ...own('/grammar/parser.c', 2, 100_000),
        ['_Zeverywhere', 1n, 1_000_000],
      ),
    );
    expect(hottest(counted)).toEqual(['/hot.cpp', '/cold.cpp']);
    expect(hottest(counted, 1)).toEqual(['/hot.cpp']);
  });
});

describe('the question to the compiler', () => {
  it('is the command of the build, but for the profile, what it writes and the ready header', () => {
    const command =
      'cmake -E env A=b /x/ccache.sh /usr/bin/ccache /usr/bin/clang++ -DX -I/src/include -O3 -flto=thin ' +
      '-march=x86-64-v2 -fprofile-use=/b/p.profdata -Wno-backend-plugin -mllvm -pgo-cold-func-opt=optsize -Xclang -include-pch -Xclang /b/pch.hxx.pch ' +
      '-Xclang -include -Xclang /b/pch.hxx -MD -MT o -MF o.d -o a.cpp.o -c /src/a.cpp';
    expect(probeOf({ directory: '/b', file: '/src/a.cpp', command })).toEqual({
      source: '/src/a.cpp',
      argv: [
        ...['/usr/bin/clang++', '-DX', '-I/src/include', '-O3', '-flto=thin', '-march=x86-64-v2'],
        ...['-Wno-backend-plugin', '-mllvm', '-pgo-cold-func-opt=optsize'],
        ...['-Xclang', '-include', '-Xclang', '/b/pch.hxx'],
        ...['-fprofile-generate', '-g0', '-w', '-S', '-emit-llvm', '-o', '-', '/src/a.cpp'],
      ],
      cwd: '/b',
      profile: '/b/p.profdata',
    });
  });
});

describe('the fit', () => {
  const counted = countedIn(
    text(['/a.c;own', 1n, 60], ['/a.c;gone', 2n, 10], ['_Zshared', 3n, 30], ['_Zelsewhere', 4n, 9]),
  );
  it('is the share of the functions, and of the counts, that the compiler asks for', () => {
    const now = new Map([
      [key('/a.c;own'), new Set([1n])],
      [key('_Zshared'), new Set([33n])],
      [key('_Znew'), new Set([5n])],
    ]);
    // `gone` is of that file and is not asked for; `_Zelsewhere` is of a file nobody looked at.
    expect(fitOf(counted, ['/a.c'], now)).toEqual({ functions: 1 / 3, counts: 0.6 });
  });

  it('is nothing where the files lie elsewhere now', () => {
    const now = new Map([[key('/other/a.c;own'), new Set([1n])]]);
    expect(fitOf(counted, ['/a.c'], now)).toEqual({ functions: 0, counts: 0 });
  });
});

/** The pair that a profile needs: clang, and the llvm-profdata of its version. */
const [clang, profdata] = await (async () => {
  for (const name of ['clang-18', 'clang']) {
    const found = Bun.which(name);
    if (found === null) continue;
    const tool = (await run([found, '-print-prog-name=llvm-profdata'])).stdout.trim();
    if (tool.includes('/')) return [found, tool];
  }
  return [undefined, undefined];
})();

describe.skipIf(clang === undefined && process.platform !== 'linux')(
  'a program, its profile, and its next version',
  () => {
    /** Four functions of the file's own, each of a shape that `edit` may change. */
    const source = (edit: Partial<Record<'a' | 'b' | 'c' | 'd', string>> = {}) =>
      `${['a', 'b', 'c', 'd']
        .map(
          (name) =>
            `static __attribute__((noinline)) int ${name}(int n) { int s = 0; ` +
            `for (int i = 0; i < n; i++) if (i % 3) s += i; ${edit[name as 'a'] ?? ''} return s; }`,
        )
        .join('\n')}\n__attribute__((noinline)) int never(int n) { return n > 3 ? n * n : n; }\n` +
      'int main(int n, char** v) { return n > 9 ? never(n) : a(9) + b(9) + c(9) + d(9) > 1000; }\n';

    /** Takes the profile of the first version in `dir`, and asks whether it fits what is there then. */
    async function asked(dir: string, next: string, file = 'a.c') {
      if (clang === undefined || profdata === undefined)
        throw new Error('no clang with an llvm-profdata. Fix: sudo apt install clang-18 llvm-18');
      const must = async (argv: string[], env = {}) => {
        const done = await run(argv, dir, { ...process.env, ...env });
        if (done.code !== 0) throw new Error(`${argv.join(' ')}: ${done.stderr}`);
      };
      const first = join(dir, 'a.c');
      await Bun.write(first, source());
      await must([clang, '-O2', '-fprofile-generate', first, '-o', 'program']);
      await must(['./program'], { LLVM_PROFILE_FILE: join(dir, 'counts/%p.profraw') });
      await must([profdata, ...mergeOf(dir)]);
      const now = join(dir, file);
      await Bun.write(now, next);
      const command = `${clang} -O2 -g -fprofile-use=${dir}/profdata -o a.o -c ${now}`;
      await Bun.write(
        join(dir, 'compile_commands.json'),
        JSON.stringify([{ directory: dir, command, file: now }]),
      );
      return run([process.execPath, 'run', FIT, dir], REPO_ROOT);
    }

    it('reads what the compiler says on each system: Windows writes its names in quotes', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      await Bun.write(
        join(scratch.dir, 'a.cpp'),
        'static __attribute__((noinline)) int own(int n) { return n > 2 ? n * 3 : n; }\n' +
          'int out(int n) { return own(n) + 1; }\n',
      );
      for (const [target, names] of [
        ['x86_64-pc-windows-msvc', ['?out@@YAHH@Z', 'a.cpp;?own@@YAHH@Z']],
        ['arm64-apple-macos12', ['_Z3outi', 'a.cpp;_ZL3owni']],
        ['x86_64-linux-musl', ['_Z3outi', 'a.cpp;_ZL3owni']],
      ] as const) {
        const options = ['-O2', '-flto=thin', '-fprofile-generate', '-S', '-emit-llvm', '-o', '-'];
        const argv = [clang ?? '', `--target=${target}`, ...options, 'a.cpp'];
        const { stdout } = await run(argv, scratch.dir);
        const keys = recordsIn(stdout).map(([key]) => key);
        expect({ target, keys: keys.sort() }).toEqual({ target, keys: names.map(key).sort() });
      }
    });

    it('fits the code it was taken from, and code that did not change its functions', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const same = await asked(scratch.dir, `/* later */\n${source()}`);
      expect(same).toMatchObject({ code: 0, stderr: '' });
      expect(same.stdout).toContain('100% of the functions');
    });

    it('has what never ran, with a count of zero: without it the compiler makes that fast, not small', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      await asked(scratch.dir, source());
      const counted = countedIn(await Bun.file(join(scratch.dir, 'profile.txt')).text());
      expect(counted.get('never')?.count).toBe(0);
      expect(counted.get('main')?.count).toBeGreaterThan(0);
    });

    it('is red when too much of it changed, and says what to do', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const other = 'while (s > 100) s -= n > 4 ? 7 : 3;';
      // One of six changed: the rest of the gain is there, and what is gone is said.
      const one = await asked(scratch.dir, source({ a: other }));
      expect(one.code).toBe(0);
      expect(one.stderr).toContain('83% of the functions');
      const done = await asked(scratch.dir, source({ a: other, b: other }));
      expect(done.code).toBe(1);
      expect(done.stderr).toContain('66% of the functions');
      expect(done.stderr).toContain('bin/dev profile-release');
    });

    it('is red when the sources lie elsewhere: a static function is known by its path', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const done = await asked(scratch.dir, source(), 'moved.c');
      expect(done.code).toBe(1);
      expect(done.stderr).toContain(`not built from there any more: ${scratch.dir}/a.c`);
    });
  },
);

describe('in the container of the Linux build', () => {
  it('has all that it imports, and the Bun of this repository', async () => {
    const dockerfile = await Bun.file(`${REPO_ROOT}/docker/release.Dockerfile`).text();
    const copied = [...dockerfile.matchAll(/^COPY (scripts\/.+) \S+$/gm)].flatMap(
      ([, files = '']) => files.split(' '),
    );
    expect(copied.sort()).toEqual(await importClosure(REPO_ROOT, [FIT]));
    const bun = (await Bun.file(`${REPO_ROOT}/.bun-version`).text()).trim();
    expect(dockerfile).toContain(`FROM oven/bun:${bun}-alpine@sha256:`);
    // After the link: what it reads changes without a compile of the engine again.
    expect(dockerfile.indexOf('COPY scripts/')).toBeGreaterThan(
      dockerfile.indexOf('cmake --build --preset release-static'),
    );
    // Each RUN has the mounts it names and no other: the sources of what is not ours are in one.
    const [configures, looks] = [
      'cmake --preset release-static',
      `bun run ${FIT} build/release-static`,
    ]
      .map((command) => dockerfile.split(/^(?=RUN )/m).find((step) => step.includes(command)))
      .map((step) => /^RUN (--mount=\S+)/.exec(step ?? '')?.[1]);
    expect(looks).toBe(configures ?? 'a mount');
  });
});
