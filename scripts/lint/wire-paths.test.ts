import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './wire-paths.ts';

describe('wire-paths', () => {
  it('flags a path made of a string, or joined with one of a record', async () => {
    const fx = await fixture({
      'engine/src/session/a.cpp': 'fs::path named(project_path);\n',
      'engine/src/lsp/b.cpp': 'int x;\nreturn root / std::filesystem::path(relative);\n',
      'engine/src/mcp/tools/c.cpp': 'open(env.root / rec.path, text);\nread(root / r->path);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'engine/src/lsp/b.cpp:2',
      'engine/src/mcp/tools/c.cpp:1',
      'engine/src/mcp/tools/c.cpp:2',
      'engine/src/session/a.cpp:1',
    ]);
  });

  it('leaves literals, paths, declarations and other layers alone', async () => {
    const fx = await fixture({
      'engine/src/session/a.cpp':
        'fs::path root_of(const Host& host) {\nfs::path none;\nfs::path b(std::move(a));\n' +
        'auto c = fs::path("ulsp.toml") / core::path_from_utf8(rec.path);\nfs::path();\n' +
        'auto d = root / plan.path();\n// fs::path(relative)\n',
      'engine/src/cache/b.cpp': 'fs::path(name);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
