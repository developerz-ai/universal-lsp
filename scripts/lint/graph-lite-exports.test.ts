import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './graph-lite-exports.ts';

const CLEAN_HEADER = `
#define GRAPH_LITE_API
GRAPH_LITE_API void graph_lite_version(int* major, int* minor, int* patch);
GRAPH_LITE_API graph_lite_status graph_lite_graph_create(graph_lite_graph** out);
`;

// The sub-header directory is part of the public header set: every fixture has one.
const CLEAN_SUB = { 'graph-lite/include/graph-lite/core.h': '#define GRAPH_LITE_API\n' };

describe('graph-lite-exports', () => {
  it('passes intentional C ABI declarations', async () => {
    const fx = await fixture({ 'graph-lite/include/graph-lite.h': CLEAN_HEADER, ...CLEAN_SUB });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('fails loudly when the sub-header directory cannot be enumerated', async () => {
    // A missing (or unlistable) directory would leave every sub-header unchecked.
    const fx = await fixture({ 'graph-lite/include/graph-lite.h': CLEAN_HEADER });
    await expect(run(fx.root)).rejects.toThrow();
    fx.dispose();
  });

  it('flags an exported declaration outside the audited ABI allowlist', async () => {
    const fx = await fixture({
      'graph-lite/include/graph-lite.h':
        '#define GRAPH_LITE_API\nGRAPH_LITE_API void graph_lite_internal_reset(void);\n',
      ...CLEAN_SUB,
    });
    const findings = await run(fx.root);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('graph-lite/include/graph-lite.h');
    expect(findings[0]?.message).toContain('graph_lite_internal_reset');
    expect(findings[0]?.message).toContain('allowlist');
    fx.dispose();
  });

  it('scans the sub-headers the umbrella includes', async () => {
    const fx = await fixture({
      'graph-lite/include/graph-lite.h': CLEAN_HEADER,
      'graph-lite/include/graph-lite/core.h':
        '#define GRAPH_LITE_API\nGRAPH_LITE_API void graph_lite_hidden_hook(void);\n',
    });
    const findings = await run(fx.root);
    expect(findings).toHaveLength(1);
    expect(findings[0]?.file).toBe('graph-lite/include/graph-lite/core.h');
    expect(findings[0]?.message).toContain('graph_lite_hidden_hook');
    fx.dispose();
  });

  it('passes the audited real header', async () => {
    expect(await run()).toEqual([]);
  });
});
