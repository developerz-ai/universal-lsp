/** A session for the soak's own tests: each tool call is answered by a function, not a process. */
import type { Obj } from '../mcp/shapes.ts';
import type { Asks } from './agents.ts';

export interface FakeCall {
  tool: string;
  args: Obj;
  timeoutMs: number;
}

/** `answer` returns the call's text; null: no answer within its timeout. */
export function fakeSession(answer: (call: FakeCall) => string | null): Asks {
  return {
    open: true,
    async request(_method, params, timeoutMs = 30_000) {
      const { name, arguments: args } = params as { name: string; arguments: Obj };
      const text = answer({ tool: name, args, timeoutMs });
      const msg = text === null ? null : { result: { content: [{ type: 'text', text }] } };
      return { id: 1, ms: 0, msg };
    },
  };
}
