import { describe, expect, it } from 'bun:test';

import { fixture } from './fixture.ts';
import { gccArgs, gccInstalls } from './tidy-gcc.ts';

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
    await expect(args([])).rejects.toThrow('(/g/16, /g/14, /g/13)');
    await expect(args([])).rejects.toThrow('sudo apt install g++-13');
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
