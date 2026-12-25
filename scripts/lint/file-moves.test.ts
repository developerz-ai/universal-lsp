import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './file-moves.ts';

describe('file-moves', () => {
  it('flags each way to rename a file by hand', async () => {
    const fx = await fixture({
      'engine/src/a.cpp': 'fs::rename(from, to, error);\nstd::filesystem::rename(from, to);\n',
      'cli/b.cpp': '::MoveFileExW(from, to, 0);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['cli/b.cpp:1', 'engine/src/a.cpp:1', 'engine/src/a.cpp:2']);
  });

  it('leaves the one that waits, a comment, a test and graph-lite alone', async () => {
    const fx = await fixture({
      'engine/src/core/move_file.cpp': 'std::filesystem::rename(from, to, refused);\n',
      'engine/src/a.cpp': '// not fs::rename(\nerror = core::move_file(from, to);\n',
      'tests/engine/a_test.cpp': 'fs::rename(from, to);\n',
      'graph-lite/src/a.cpp': '::MoveFileExW(from, to, 0);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
