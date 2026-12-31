import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync } from 'node:fs';
import { basename, dirname, join } from 'node:path';

import { run } from '../lib/cmd.ts';
import { REPO_ROOT } from '../lib/git.ts';
import { scratchDir } from '../lib/scratch.ts';
import { importClosure } from '../lib/script-imports.ts';
import { mergeOf } from './profile.ts';
import { countedIn, fitOf, hottest, type Probe, probesOf, recordsIn } from './profile-fit.ts';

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
      [
        '_Z1fv',
        {
          shapes: new Map([
            [7n, 7],
            [9n, 1],
          ]),
          count: 8,
        },
      ],
      ['/a.c;g', { shapes: new Map([[18446744073709551615n, 1]]), count: 1 }],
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
  const profile = '-fprofile-use=/b/p.profdata';
  const tail = ['-g0', '-w', '-S', '-emit-llvm', '-o', '-'];

  it('is the command of the build, but for what it writes and the ready header', () => {
    const command =
      'cmake -E env A=b /x/ccache.sh /usr/bin/ccache /usr/bin/clang++ -DX -I/src/include -O3 -flto=thin ' +
      `-march=x86-64-v2 ${profile} -mllvm -pgo-cold-func-opt=optsize ` +
      '-Xclang -include-pch -Xclang /b/pch.hxx.pch ' +
      '-Xclang -include -Xclang /b/pch.hxx -MD -MT o -MF o.d -o a.cpp.o -c /src/a.cpp';
    const ninja = 'build a.cpp.o: CXX_COMPILER__a_ /src/a.cpp | /b/pch.hxx || order\n';
    const probes = probesOf([{ directory: '/b', file: '/src/a.cpp', command }], ninja);
    const probe = probes.get('/src/a.cpp') as Probe;
    expect(probe).toMatchObject({ cwd: '/b', profile: '/b/p.profdata' });
    const options = [
      ...['/usr/bin/clang++', '-DX', '-I/src/include', '-O3', '-flto=thin', '-march=x86-64-v2'],
      ...['-mllvm', '-pgo-cold-func-opt=optsize'],
      ...['-Xclang', '-include', '-Xclang', '/b/pch.hxx'],
    ];
    // What would be counted, and what the build itself asks for.
    expect(probe.counting).toEqual([...options, '-fprofile-generate', ...tail, '/src/a.cpp']);
    expect(probe.using).toEqual([...options, profile, ...tail, '/src/a.cpp']);
  });

  it('has the file as Ninja spells it: on Windows the list of the commands has it with backslashes', () => {
    // CMake writes both, and only build.ninja is what the compiler gets. The names in the profile are
    // `D:/a/x y.c;f`, and those of the list would be of no function.
    const words = ['clang++.exe', profile, '-o', 'x.obj', '-c', 'D:\\a\\x y.c'];
    const commands = [{ directory: 'D:/b', file: 'D:/a/x y.c', arguments: words }];
    const ninja =
      'rule C_COMPILER__x\n  command = c -c $in\n\n' +
      'build CMakeFiles/x.dir/D_/a/x$ y.c.obj: C_COMPILER__x_unscanned_Release D$:/a/x$ y.c || order\n' +
      'build x.lib: C_STATIC_LIBRARY_LINKER__x_Release CMakeFiles/x.dir/D_/a/x$ y.c.obj\n';
    const probes = probesOf(commands, ninja);
    expect([...probes.keys()]).toEqual(['D:/a/x y.c']);
    expect(probes.get('D:/a/x y.c')?.using.at(-1)).toBe('D:/a/x y.c');
    // One that Ninja does not build is no question: nobody knows how the compiler was given it.
    expect(probesOf(commands, 'build all: phony x.lib\n').size).toBe(0);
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
    expect(fitOf(counted, ['/a.c'], now)).toEqual({
      ...{ functions: 1 / 3, counts: 0.6 },
      ...{ asked: 3, known: 2 },
    });
  });

  it('is of the counts of the shapes that are still there, and not of all that a name has', () => {
    const shapes = countedIn(text(['/a.c;own', 1n, 1], ['/a.c;own', 2n, 999]));
    const fit = (...now: bigint[]) =>
      fitOf(shapes, ['/a.c'], new Map([[key('/a.c;own'), new Set(now)]])).counts;
    expect([fit(1n), fit(2n), fit(1n, 2n), fit(3n)]).toEqual([0.001, 0.999, 1, 0]);
  });

  it('is nothing where the files lie elsewhere now', () => {
    const now = new Map([[key('/other/a.c;own'), new Set([1n])]]);
    expect(fitOf(counted, ['/a.c'], now)).toEqual({
      ...{ functions: 0, counts: 0 },
      ...{ asked: 2, known: 0 },
    });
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
    async function asked(dir: string, next: string, file = 'a.c', compiler = clang) {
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
      const command = `${compiler} -O2 -g -fprofile-use=${dir}/profdata -o a.o -c ${now}`;
      await Bun.write(
        join(dir, 'compile_commands.json'),
        JSON.stringify([{ directory: dir, command, file: now }]),
      );
      await Bun.write(join(dir, 'build.ninja'), `build a.o: C_COMPILER__a_ ${now}\n`);
      // Named as docker/release.Dockerfile does, from where it is.
      return run([process.execPath, 'run', join(REPO_ROOT, FIT), basename(dir)], dirname(dir));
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
        const keys = recordsIn(stdout).map(({ key }) => key);
        expect({ target, keys: keys.sort() }).toEqual({ target, keys: names.map(key).sort() });
      }
    });

    it('fits the code it was taken from, and code that did not change its functions', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const same = await asked(scratch.dir, `/* later */\n${source()}`);
      expect(same).toMatchObject({ code: 0, stderr: '' });
      expect(same.stdout).toContain('100% of the functions');
      // Asked with the build's own options, the compiler took them.
      expect(same.stdout).toMatch(/a\.c: counts for \d of its \d functions/);
    });

    it('has what never ran, with a count of zero: without it the compiler makes that fast, not small', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      await asked(scratch.dir, source());
      const counted = countedIn(await Bun.file(join(scratch.dir, 'profile.txt')).text());
      expect(counted.get('never')?.count).toBe(0);
      expect(counted.get('main')?.count).toBeGreaterThan(0);
    });

    it('is no warning of the build where a function changed, with every other one of LLVM an error', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const { dir } = scratch;
      await asked(dir, source({ a: 'while (s > 100) s -= n > 4 ? 7 : 3;' }));
      const built = (...options: string[]) => {
        const argv = ['-O2', '-Werror', `-fprofile-use=${dir}/profdata`, ...options];
        return run([clang ?? '', ...argv, '-o', 'a.o', '-c', join(dir, 'a.c')], dir);
      };
      // The group is the one of all that a pass of LLVM's says: cmake/ReleaseStatic.cmake leaves it on.
      expect((await built()).stderr).toMatch(/\(hash mismatch\) a .*\[-Werror,-Wbackend-plugin\]/);
      const cmake = await Bun.file(`${REPO_ROOT}/cmake/ReleaseStatic.cmake`).text();
      expect(cmake).toContain('"SHELL:-mllvm -no-pgo-warn-mismatch"');
      expect(await built('-mllvm', '-no-pgo-warn-mismatch')).toMatchObject({ code: 0, stderr: '' });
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

    it('says what it compared when it finds nothing', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const { dir } = scratch;
      // Nothing is built from there: a static function is known by its path.
      const moved = await asked(dir, source(), 'moved.c');
      expect(moved.code).toBe(1);
      expect(moved.stderr).toContain('compared 1 file(s) with 1 of the build: none in common');
      expect(moved.stderr).toContain(`the first of the profile: ${dir}/a.c\n`);
      expect(moved.stderr).toContain(`the first of the build: ${dir}/moved.c\n`);
      // The file is there and none of its functions.
      const next = 'static int x(int n) { return n; }\nint y(int n) { return x(n); }\n';
      const other = await asked(dir, next);
      expect(other.code).toBe(1);
      expect(other.stderr).toMatch(
        /compared 4 function\(s\) with \d of the compiler: none in common/,
      );
      expect(other.stderr).toMatch(/the first of the profile: \S+\/a\.c;[abcd]\n/);
      expect(other.stderr).toMatch(/the first of the compiler: \S+\n/);
    });

    it("goes by the fit where the compiler cannot say what it takes: Apple's crashes there", async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const crashes = join(scratch.dir, 'clang');
      const when =
        'case "$*" in *-fprofile-use=*) echo "Segmentation fault: 11" >&2; exit 1 ;; esac';
      await Bun.write(crashes, `#!/bin/sh\n${when}\nexec ${clang} "$@"\n`);
      chmodSync(crashes, 0o755);
      const done = await asked(scratch.dir, source(), 'a.c', crashes);
      expect(done.code).toBe(0);
      expect(done.stdout).toContain('100% of the functions');
      expect(done.stderr).toMatch(/does not say what it takes .*exited 1: Segmentation fault: 11/s);
    });

    /** The same of three files: `a.c` ran most, and less than the two others together. */
    async function askedOfThree(dir: string, laterInA: string, optionsOfB?: string) {
      if (clang === undefined || profdata === undefined) throw new Error('no clang: see asked()');
      const must = async (argv: string[], env = {}) => {
        const done = await run(argv, dir, { ...process.env, ...env });
        if (done.code !== 0) throw new Error(`${argv.join(' ')}: ${done.stderr}`);
      };
      const text = (file: string, functions: number, times: number, more = '') => {
        const names = Array.from({ length: functions }, (_, i) => `${file}${i}`);
        const loops = names.map(
          (name) =>
            `static __attribute__((noinline)) int ${name}(int n) { int s = 0; ` +
            `for (int i = 0; i < n; i++) if (i % 3) s += i; ${more} return s; }\n`,
        );
        const all = names.map((name) => `${name}(${times})`).join(' + ');
        return `${loops.join('')}int all_${file}(void) { int s = ${all}; ${more} return s; }\n`;
      };
      const main =
        'int all_a(void);\nint all_b(void);\nint main(void) { return all_a() + all_b() + all_c() == 1; }\n';
      const files = ['a', 'b', 'c'].map((name) => join(dir, `${name}.c`));
      const [a = '', b = '', c = ''] = files;
      await Bun.write(a, text('a', 4, 100));
      await Bun.write(b, text('b', 14, 26));
      await Bun.write(c, text('c', 8, 45) + main);
      await must([clang, '-O2', '-fprofile-generate', ...files, '-o', 'program']);
      await must(['./program'], { LLVM_PROFILE_FILE: join(dir, 'counts/%p.profraw') });
      await must([profdata, ...mergeOf(dir)]);
      await Bun.write(a, text('a', 4, 100, laterInA));
      const use = `-fprofile-use=${dir}/profdata`;
      const commands = files.map((file) => {
        const options = file === b ? (optionsOfB ?? use) : use;
        return { directory: dir, command: `${clang} -O2 ${options} -o x.o -c ${file}`, file };
      });
      await Bun.write(join(dir, 'compile_commands.json'), JSON.stringify(commands));
      const rules = files.map((file) => `build x.o: C_COMPILER__a_ ${file}\n`);
      await Bun.write(join(dir, 'build.ninja'), rules.join(''));
      return run([process.execPath, 'run', join(REPO_ROOT, FIT), basename(dir)], dirname(dir));
    }

    it('asks what is taken of a file that has something to take', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const done = await askedOfThree(scratch.dir, 'while (s > 100) s -= s % 5 > 2 ? 7 : 3;');
      expect({ code: done.code, stderr: done.stderr }).toMatchObject({ code: 0 });
      expect(done.stdout).toMatch(/[bc]\.c: counts for [1-9]\d* of its \d+ functions/);
    });

    it('credits no file that is built without the profile', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const done = await askedOfThree(scratch.dir, '', '-g');
      expect(done.code).toBe(1);
      expect(done.stderr).toContain(`built without the profile: ${scratch.dir}/b.c`);
    });

    it('says when it is the options of the build that bring no counts', async () => {
      using scratch = scratchDir('ulsp-profile-fit-');
      const { dir } = scratch;
      // A clang that takes the option and does nothing with it.
      const deaf = join(dir, 'clang');
      const drop =
        'for w; do shift; case "$w" in -fprofile-use=*) ;; *) set -- "$@" "$w" ;; esac; done';
      await Bun.write(deaf, `#!/bin/sh\n${drop}\nexec ${clang} "$@"\n`);
      chmodSync(deaf, 0o755);
      const done = await asked(dir, source(), 'a.c', deaf);
      expect(done.code).toBe(1);
      expect(done.stderr).toMatch(/a\.c: counts for 0 of its \d functions/);
      expect(done.stderr).toContain('cmake/ReleaseStatic.cmake');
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
