import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './answer-paths.ts';

describe('answer-paths', () => {
  it('flags a path as the system writes it', async () => {
    const fx = await fixture({
      'engine/src/edit/a.cpp':
        'auto a = core::path_text(below(to, root)) + " is there";\nthrow Error(path.string() + why);\n',
      'engine/src/mcp/tools/b.cpp': 'int x;\nf.body += path_->string();\nf.body += p.u8string();\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'engine/src/edit/a.cpp:1',
      'engine/src/edit/a.cpp:2',
      'engine/src/mcp/tools/b.cpp:2',
      'engine/src/mcp/tools/b.cpp:3',
    ]);
  });

  it('leaves the shared spelling, comments and the root alone', async () => {
    const fx = await fixture({
      'engine/src/edit/a.cpp':
        'auto a = core::path_beneath(root, to) + core::path_to_utf8(to);\n// path.string()\n',
      'engine/src/mcp/code_tools.cpp': 'frame.root = core::path_text(host.root());\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
