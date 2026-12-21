import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './workspace-languages.ts';

describe('workspace-languages', () => {
  it('flags an official-only lookup outside the allowlist, one finding per line', async () => {
    const fx = await fixture({
      'engine/src/mcp/tools/map.cpp':
        'auto& r = analysis::parse::LanguageRegistry::builtin();\nauto* t = types::builtin_rule_index(id);\n',
      'analysis/src/resolve/imports.cpp':
        '// LanguageRegistry::builtin() in a comment is fine\nconst auto* row = find_official_row(id);\n',
      'engine/src/lsp/assist.cpp': 'return official_language(*row).spec.completion;\n',
      'engine/src/lsp/service.cpp': 'if (types::has_builtin_type_rules(id)) {}\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual([
      'analysis/src/resolve/imports.cpp:2',
      'engine/src/lsp/assist.cpp:1',
      'engine/src/lsp/service.cpp:1',
      'engine/src/mcp/tools/map.cpp:1',
      'engine/src/mcp/tools/map.cpp:2',
    ]);
    fx.dispose();
  });

  it('allows the definitions and the bases, exactly', async () => {
    const fx = await fixture({
      'analysis/src/parse/language_registry.cpp':
        'const LanguageRegistry& LanguageRegistry::builtin() {}\n',
      'analysis/src/grammars/official_languages.cpp':
        'const RuleIndex* builtin_rule_index(id) {}\n',
      'engine/src/session/host_state.cpp': 'return analysis::parse::LanguageRegistry::builtin();\n',
      'engine/src/session/host_state_extra.cpp':
        'return analysis::parse::LanguageRegistry::builtin();\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`);
    expect(where).toEqual(['engine/src/session/host_state_extra.cpp:1']);
    fx.dispose();
  });

  it('the real tree is clean', async () => {
    expect(await run()).toEqual([]);
  });
});
