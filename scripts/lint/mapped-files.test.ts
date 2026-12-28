import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './mapped-files.ts';

describe('mapped-files', () => {
  it('flags a source that is mapped, by the reader or by hand', async () => {
    const fx = await fixture({
      'engine/src/index/a.cpp': 'int x;\nauto f = core::MappedFile::map(root / path);\n',
      'analysis/src/b.cpp': 'void* p = ::mmap(nullptr, n, PROT_READ, MAP_PRIVATE, fd, 0);\n',
      'daemon/c.cpp': 'auto* v = MapViewOfFile(m.get(), FILE_MAP_READ, 0, 0, n);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/b.cpp:1', 'daemon/c.cpp:1', 'engine/src/index/a.cpp:2']);
  });

  it('leaves the cache, the reader itself, the signal stack and comments alone', async () => {
    const fx = await fixture({
      'engine/src/cache/pack.cpp': 'auto f = core::MappedFile::map(dir / name);\n',
      'engine/src/core/mapped_file.cpp': 'void* v = ::mmap(nullptr, n, PROT_READ, 0, fd, 0);\n',
      'engine/src/crash/handler_posix.cpp': 'void* m = ::mmap(nullptr, n, 0, 0, -1, 0);\n',
      'engine/src/index/b.cpp': '// MappedFile::map(x)\nauto f = core::MappedFile::open(x);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
