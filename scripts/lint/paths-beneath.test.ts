import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './paths-beneath.ts';

describe('paths-beneath', () => {
  it('flags what opens a path and follows it', async () => {
    const fx = await fixture({
      'engine/src/index/a.cpp': 'int x;\nauto t = core::read_file(root / path);\n',
      'engine/src/mcp/tools/b.cpp': 'auto f = core::MappedFile::open(root / path);\n',
      'engine/src/workspace/c.cpp':
        'auto t = read_config_if_exists(top / ".gitignore");\nstd::ifstream in(root / path);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'engine/src/index/a.cpp:2',
      'engine/src/mcp/tools/b.cpp:1',
      'engine/src/workspace/c.cpp:1',
      'engine/src/workspace/c.cpp:2',
    ]);
  });

  it('leaves what opens below a root, the files of others and comments alone', async () => {
    const fx = await fixture({
      'engine/src/index/a.cpp':
        '// core::read_file(x)\nauto f = core::MappedFile::open_beneath(root, path);\n',
      'engine/src/index/history.cpp': 'auto t = workspace::read_text_if_exists(dir / file);\n',
      'engine/src/workspace/d.cpp': 'auto t = read_git_rules(root, ".gitattributes");\n',
      'engine/src/cli/e.cpp': 'auto t = core::read_file(file);\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
