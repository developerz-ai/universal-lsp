/** What the soak's clients ask: every tool, about a rare name and about a common one. */
import { readFileSync } from 'node:fs';
import { join } from 'node:path';

import type { McpClient } from '../mcp/client.ts';
import { type ArgContext, argsFor, type Obj, resultOf, textOf } from '../mcp/shapes.ts';
import { QaError } from './stats.ts';

/** One file in this many writes the name. */
const ONE_IN = 10;

/**
 * Of `names`, the one that the number of `texts` with it, as a whole word, is nearest to one
 * in ten; the first of several. Null when no text has any.
 */
export function commonName(texts: Iterable<string>, names: Iterable<string>): string | null {
  const files = new Map([...names].map((n) => [n, 0]));
  let total = 0;
  for (const text of texts) {
    total++;
    for (const word of new Set(text.match(/\w+/g))) {
      const seen = files.get(word);
      if (seen !== undefined) files.set(word, seen + 1);
    }
  }
  let best: string | null = null;
  let nearest = Number.POSITIVE_INFINITY;
  for (const [name, count] of files) {
    const off = Math.abs(count - total / ONE_IN);
    if (count > 0 && off < nearest) [best, nearest] = [name, off];
  }
  return best;
}

export interface Question {
  tool: string;
  args: Obj;
  /** The tool, and its first operand where the contexts differ in it. */
  label: string;
}

/** Every tool in turn about the first of `asked`, then about the next: each as often. */
export function questionsOf(
  tools: Array<{ name: string; inputSchema: Obj }>,
  asked: ArgContext[],
): Question[] {
  return asked.flatMap((ctx) =>
    tools.map((t) => {
      const args = argsFor(t.inputSchema, ctx);
      const same = asked.every(
        (other) => JSON.stringify(argsFor(t.inputSchema, other)) === JSON.stringify(args),
      );
      return { tool: t.name, args, label: same ? t.name : `${t.name} ${ctx.symbols[0]}` };
    }),
  );
}

/**
 * `ctx` about a name that one source in ten writes instead of the first file's own: what is
 * looked for in 260 files and not in 20 is another cost. As an agent asks: `explore` by the
 * name, then what wants one symbol by the handle that answer has first.
 */
export async function askedOften(
  c: McpClient,
  ctx: ArgContext,
  root: string,
  sources: string[],
  names: string[],
): Promise<ArgContext> {
  const texts = sources.map((f) => readFileSync(join(root, f), 'utf8'));
  const name = commonName(texts, names);
  if (name === null) throw new QaError(`no source of ${root} writes the name of one`);
  const r = await c.request('tools/call', { name: 'explore', arguments: { query: name } }, 30_000);
  const handle = /#[0-9a-f]{6,}/.exec(textOf(resultOf(r.msg)))?.[0];
  if (!handle) throw new QaError(`explore of "${name}" names no symbol`);
  return { ...ctx, symbols: [name, ...ctx.symbols], handles: [handle, ...ctx.symbols] };
}
