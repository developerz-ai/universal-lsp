import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './sqlite-boundary.ts';

describe('sqlite-boundary', () => {
  it('flags SQLite outside the exporter, one finding per line', async () => {
    const fx = await fixture({
      'engine/src/index/queries.cpp': '#include <sqlite3.h>\nsqlite3_open(path, &db);\n',
      'engine/src/mcp/tools/x.cpp': '// sqlite3_exec in a comment is fine\nint x = 1;\n',
      'cli/main.cpp': '#include "sqlite3.h"\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'cli/main.cpp:1',
      'engine/src/index/queries.cpp:1',
      'engine/src/index/queries.cpp:2',
    ]);
    fx.dispose();
  });

  it('allows engine/src/export/ and nothing beside it', async () => {
    const fx = await fixture({
      'engine/src/export/sqlite_export.cpp': '#include <sqlite3.h>\nsqlite3_close(db);\n',
      'engine/include/engine/export/sqlite_export.hpp': '#include <sqlite3.h>\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`);
    expect(where).toEqual(['engine/include/engine/export/sqlite_export.hpp:1']);
    fx.dispose();
  });

  it('the real tree is clean', async () => {
    expect(await run()).toEqual([]);
  });
});
