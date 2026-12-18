import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { registeredNames, run } from './request-names.ts';

const allowlist = (names: string[]) =>
  `// request-names: begin\nconstexpr auto requests = std::to_array<std::string_view>({\n${names
    .map((n) => `    "${n}",`)
    .join('\n')}\n});\n// request-names: end\n`;

describe('registeredNames', () => {
  it('reads every registration spelling, across lines and through a loop', () => {
    const source = `
      dispatcher_.add_request(
          "textDocument/hover", handler);
      service.add_document_request(dispatcher, "textDocument/definition", Tier::x, h);
      add_notification("exit", h);
      for (const char* method : {"textDocument/prepareCallHierarchy", "textDocument/prepareTypeHierarchy"}) {
          service.add_document_request(dispatcher, method, Tier::structure, h);
      }
      return ToolSpec{
          .name = "explore",`;
    expect(registeredNames(source).sort()).toEqual([
      'exit',
      'explore',
      'textDocument/definition',
      'textDocument/hover',
      'textDocument/prepareCallHierarchy',
      'textDocument/prepareTypeHierarchy',
    ]);
  });
});

describe('request-names', () => {
  it('names a registered method the allowlist does not have', async () => {
    const fx = await fixture({
      'engine/src/core/allowlist.cpp': allowlist(['textDocument/hover']),
      'engine/src/lsp/a.cpp':
        'd.add_request(\n  "textDocument/hover", h);\nd.add_request("ulsp/new", h);\n',
    });
    try {
      expect(
        (await run(fx.root)).map(({ file, line, message }) => `${file}:${line} ${message}`),
      ).toEqual([
        "engine/src/lsp/a.cpp:3 'ulsp/new' is registered but not in engine/src/core/allowlist.cpp: a crash file names it as `request`, and a report drops what the list lacks. Add it there.",
      ]);
    } finally {
      fx.dispose();
    }
  });

  it('passes the real tree', async () => {
    expect(await run()).toEqual([]);
  });
});
