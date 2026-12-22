import { describe, expect, it } from 'bun:test';

import { McpClient } from '../mcp/client.ts';
import { settle } from './agents.ts';

describe('settling a workspace', () => {
  it('ends at once, reported lost, when the session closes', async () => {
    // Reads the initialize request, then exits: every later call finds the session closed.
    await using c = new McpClient(['sh', '-c', 'read -r _'], '/', {});
    const started = performance.now();
    const r = await settle(c, 300_000);
    expect(r).toEqual({ ms: null, last: 'session lost' });
    expect(performance.now() - started).toBeLessThan(2_000);
  });
});
