import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './kind-lists.ts';

describe('kind-lists', () => {
  it('flags a private list of type kinds or callables, across lines too', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'bool f(DefKind k) {\n  return k == DefKind::class_ ||\n         k == DefKind::type;\n}\n',
      'engine/src/b.cpp':
        'if (k != analysis::graph::NodeKind::function &&\n' +
        '    k != analysis::graph::NodeKind::method) {\n}\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(['analysis/src/a.cpp:2', 'engine/src/b.cpp:1']);
  });

  it('flags a default in a switch over kinds, not one beside it', async () => {
    const fx = await fixture({
      'engine/src/a.cpp':
        'switch (kind) {\ncase NodeKind::file:\n  return 1;\ndefault:\n  return 0;\n}\n' +
        'switch (edge) {\ncase EdgeKind::calls:\n  return 1;\ndefault:\n  return 0;\n}\n' +
        'switch (kind) {\ncase DefKind::route: {\n  switch (n) { default: break; }\n}\n}\n',
    });
    expect((await run(fx.root)).map((f) => `${f.file}:${f.line}`)).toEqual(['engine/src/a.cpp:1']);
  });

  it('leaves one kind, a kind of each role, prose and the tests alone', async () => {
    const fx = await fixture({
      'analysis/src/a.cpp':
        'if (names_type(k) && k != DefKind::interface) {}\n' +
        'if (k == DefKind::function || k == DefKind::constant) {}\n' +
        '// k == DefKind::class_ || k == DefKind::type\n',
      'tests/analysis/a_test.cpp': 'k == DefKind::class_ || k == DefKind::type;\n',
    });
    expect(await run(fx.root)).toEqual([]);
  });
});
