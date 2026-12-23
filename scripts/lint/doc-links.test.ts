import { describe, expect, it, setDefaultTimeout } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { anchors, run } from './doc-links.ts';

// Reads every document in the tree: past 5 s on a loaded machine.
setDefaultTimeout(60_000);

describe('doc-links', () => {
  it('flags a link to a file that does not exist', async () => {
    const fx = await fixture({ 'docs/README.md': 'See [spec](spec.md).\n' });
    const findings = await run(fx.root);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.message).toContain('dead link');
    fx.dispose();
  });

  it('resolves a relative link that climbs out of its directory', async () => {
    const fx = await fixture({
      'docs/engine/README.md': 'See [spec](../spec.md).\n',
      'docs/spec.md': '# Spec\n',
    });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('ignores external links', async () => {
    const fx = await fixture({
      'README.md': '[site](https://example.com/#x) [mail](mailto:a@b.c)\n',
    });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('flags an anchor no heading of the file has, its own included', async () => {
    const fx = await fixture({
      'a.md': '# Top\n[x](b.md#section) [y](b.md#b) [z](#top) [w](#gone) [c](c.cpp#L10)\n',
      'b.md': '# B\n',
      'c.cpp': 'int c;\n',
    });
    const messages = (await run(fx.root)).map((f) => f.message);
    expect(messages.map((m) => m.match(/dead anchor "([^"]+)"/)?.[1])).toEqual([
      'b.md#section',
      '#gone',
    ]);
    fx.dispose();
  });

  it('spells an anchor the way GitHub does', () => {
    const ids = anchors([
      '# The `bin/qa scip` run: what, why?',
      '## From 0.x to 1.0',
      '## A [linked](x.md) title',
      '## Twice',
      '## Twice',
      '```',
      '# not a heading',
      '```',
      '<a id="by-hand"></a>',
    ]);
    expect([...ids]).toEqual([
      'the-binqa-scip-run-what-why',
      'from-0x-to-10',
      'a-linked-title',
      'twice',
      'twice-1',
      'by-hand',
    ]);
  });

  it('skips vendored third_party/ docs, and only those', async () => {
    const fx = await fixture({
      'third_party/mimalloc/src/prim/readme.md': 'See [upstream](../../doc/x.md).\n',
      'docs/third_party.md': 'See [gone](gone.md).\n',
    });
    expect((await run(fx.root)).map((f) => f.file)).toEqual(['docs/third_party.md']);
    fx.dispose();
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});
