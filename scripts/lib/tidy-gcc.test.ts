import { describe, expect, it } from 'bun:test';

import { run } from './cmd.ts';
import { fixture } from './fixture.ts';
import { PINNED_CLANG_TIDY } from './prereqs.ts';
import { gccArgs, gccInstalls, IGNORE_GCC_PCH } from './tidy-gcc.ts';

const flag = (dir: string) => `--extra-arg=--gcc-install-dir=${dir}`;

describe.skipIf(process.platform !== 'linux')('gccArgs', () => {
  const args = (readable: string[]) =>
    gccArgs(
      async () => ['/g/16', '/g/14', '/g/13'],
      async (tried) => readable.includes(tried[0] ?? 'default'),
    );

  it("leaves clang's own choice alone when it parses", async () => {
    expect(await args(['default', flag('/g/13')])).toEqual([]);
  });

  it('takes the newest GCC clang-tidy can parse', async () => {
    expect(await args([flag('/g/14'), flag('/g/13')])).toEqual([flag('/g/14')]);
  });

  it('names what it tried and the package when none will do', async () => {
    expect(args([])).rejects.toThrow('(/g/16, /g/14, /g/13)');
    expect(args([])).rejects.toThrow('sudo apt install g++-13');
  });
});

it('lists the GCCs that have a C++ library, by number and not by spelling', async () => {
  const fx = await fixture(
    Object.fromEntries(
      ['9', '13', '16'].flatMap((v) => [
        [`usr/lib/gcc/x/${v}/crtbegin.o`, ''],
        ...(v === '16' ? [] : [[`usr/include/c++/${v}/string`, '']]),
      ]),
    ),
  );
  try {
    const dir = `${fx.root}/usr/lib/gcc/x`;
    expect(gccInstalls(fx.root, 'x')).toEqual([`${dir}/13`, `${dir}/9`]);
    expect(gccInstalls(fx.root, 'y')).toEqual([]);
  } finally {
    fx.dispose();
  }
});

// A build tree GCC compiled holds GCC's precompiled headers beside each `-include`d
// cmake_pch.hxx. clang cannot read one, and under the tree's `-Werror -Winvalid-pch` it
// failed every file whose flags came from such a target: headers, which borrow a stand-in's.
const tools = Bun.which('g++') !== null && Bun.which(PINNED_CLANG_TIDY) !== null;
describe.skipIf(!tools)("a GCC-built tree's precompiled header", () => {
  it('is read as the header it was built from, as in CI where none was built', async () => {
    const fx = await fixture({
      'pch.hxx': '#include <string>\n',
      'a.cpp': 'int main() { std::string s; return static_cast<int>(s.size()); }\n',
    });
    try {
      const flags = `-std=c++20 -Werror -Winvalid-pch -include ${fx.root}/pch.hxx`;
      const header = `${fx.root}/pch.hxx`;
      const built = await run([
        'g++',
        '-std=c++20',
        '-x',
        'c++-header',
        header,
        '-o',
        `${header}.gch`,
      ]);
      expect(built.code).toBe(0);
      await Bun.write(
        `${fx.root}/compile_commands.json`,
        JSON.stringify([
          { directory: fx.root, file: `${fx.root}/a.cpp`, command: `g++ ${flags} -c a.cpp` },
        ]),
      );
      const gcc = await gccArgs();
      const tidy = (extra: string[]) =>
        run([
          PINNED_CLANG_TIDY,
          '-p',
          fx.root,
          '--checks=-*,bugprone-*',
          ...gcc,
          ...extra,
          `${fx.root}/a.cpp`,
        ]);
      const refused = await tidy([]);
      expect(refused.code).not.toBe(0);
      expect(refused.stdout + refused.stderr).toContain('is not a clang PCH file');
      expect((await tidy([IGNORE_GCC_PCH])).code).toBe(0);
    } finally {
      fx.dispose();
    }
    // Two clang-tidy runs over <string>: past 5 s on a loaded machine.
  }, 60_000);
});
