/**
 * JSON-RPC 2.0 + MCP shape checks and schema-driven tool arguments. Pure: each
 * function returns the list of problems (empty = valid) so a session report can
 * name every one. Contract: docs/engine/mcp.md, ADR 0012.
 */

export type Json = null | boolean | number | string | Json[] | { [k: string]: Json };
export type Obj = { [k: string]: Json };

const isObj = (v: unknown): v is Obj => typeof v === 'object' && v !== null && !Array.isArray(v);

export const TOOL_NAME = /^[A-Za-z0-9_.-]{1,128}$/;

/** A response to request `id`: jsonrpc 2.0, matching id, exactly one of result / error. */
export function responseProblems(msg: unknown, id: Json): string[] {
  if (!isObj(msg)) return ['response is not a JSON object'];
  const out: string[] = [];
  if (msg.jsonrpc !== '2.0') out.push(`jsonrpc is ${JSON.stringify(msg.jsonrpc)}, not "2.0"`);
  if (JSON.stringify(msg.id) !== JSON.stringify(id)) {
    out.push(`id ${JSON.stringify(msg.id)} does not echo ${JSON.stringify(id)}`);
  }
  const hasResult = 'result' in msg;
  const hasError = 'error' in msg;
  if (hasResult === hasError) out.push('must carry exactly one of result / error');
  if (hasError) {
    const e = msg.error;
    if (!isObj(e) || !Number.isInteger(e.code) || typeof e.message !== 'string') {
      out.push('error must be {code: integer, message: string}');
    }
  }
  return out;
}

export const errorCode = (msg: unknown): number | null =>
  isObj(msg) && isObj(msg.error) && typeof msg.error.code === 'number' ? msg.error.code : null;

export const resultOf = (msg: unknown): Obj | null =>
  isObj(msg) && isObj(msg.result) ? msg.result : null;

export interface ToolDef {
  name: string;
  description: string;
  inputSchema: Obj;
  annotations: Obj;
}

export function toolsListProblems(result: Obj | null): string[] {
  if (!result || !Array.isArray(result.tools)) return ['tools/list result has no tools array'];
  const out: string[] = [];
  const seen = new Set<string>();
  for (const t of result.tools) {
    if (!isObj(t)) {
      out.push('a tool entry is not an object');
      continue;
    }
    const name = String(t.name);
    if (!TOOL_NAME.test(name)) out.push(`tool name ${JSON.stringify(t.name)} breaks ${TOOL_NAME}`);
    if (seen.has(name)) out.push(`duplicate tool ${name}`);
    seen.add(name);
    if (typeof t.description !== 'string' || !t.description) out.push(`${name}: no description`);
    if (!isObj(t.inputSchema) || t.inputSchema.type !== 'object') {
      out.push(`${name}: inputSchema.type must be "object"`);
    }
    const a = t.annotations;
    if (!isObj(a) || typeof a.readOnlyHint !== 'boolean' || a.openWorldHint !== false) {
      out.push(`${name}: annotations need readOnlyHint (boolean) and openWorldHint: false`);
    }
  }
  return out;
}

export function toolsOf(result: Obj | null): ToolDef[] {
  if (!result || !Array.isArray(result.tools)) return [];
  return result.tools.filter(isObj).map((t) => ({
    name: String(t.name),
    description: String(t.description ?? ''),
    inputSchema: isObj(t.inputSchema) ? t.inputSchema : {},
    annotations: isObj(t.annotations) ? t.annotations : {},
  }));
}

/** A tools/call result: text content only (ADR 0012) and a boolean isError. */
export function toolResultProblems(result: Obj | null): string[] {
  if (!result) return ['tools/call returned no result object'];
  const out: string[] = [];
  if (!Array.isArray(result.content) || result.content.length === 0) {
    out.push('content must be a non-empty array');
  } else {
    for (const c of result.content) {
      if (!isObj(c) || c.type !== 'text' || typeof c.text !== 'string') {
        out.push('every content item must be {type: "text", text: string}');
        break;
      }
    }
  }
  if (typeof result.isError !== 'boolean') out.push('isError must be a boolean');
  return out;
}

export const textOf = (result: Obj | null): string =>
  result && Array.isArray(result.content)
    ? result.content
        .filter(isObj)
        .map((c) => String(c.text ?? ''))
        .join('\n')
    : '';

/** What QA knows about the workspace, to fill arguments with real values. */
export interface ArgContext {
  /** Symbol names or handles, best first. */
  symbols: string[];
  /** For what must be one symbol, where a name of several is refused; missing: `symbols`. */
  handles?: string[];
  /** Repo-relative paths of real files. */
  files: string[];
}

const PATHISH = /^(path|file|files|paths)$/i;
const ONE_SYMBOL = /^(handle|from|to)$/;

function valueFor(key: string, schema: Obj, ctx: ArgContext, i: number): Json {
  if (Array.isArray(schema.enum) && schema.enum.length) return schema.enum[0] as Json;
  const operands = (ONE_SYMBOL.test(key) ? ctx.handles : undefined) ?? ctx.symbols;
  const sym = operands[i % Math.max(1, operands.length)] ?? 'main';
  const file = ctx.files[0] ?? 'README.md';
  switch (schema.type) {
    case 'integer':
    case 'number':
      return typeof schema.minimum === 'number' ? Math.max(schema.minimum, 2) : 2;
    case 'boolean':
      return false;
    case 'array': {
      const items = isObj(schema.items) ? schema.items : { type: 'string' };
      return [valueFor(key, items, ctx, i)];
    }
    case 'object':
      return {};
    default:
      // Any other string is a symbol-ish operand: query, name, spec, from, to, pattern.
      return PATHISH.test(key) ? file : sym;
  }
}

/** Representative arguments: every required property, filled from the workspace. */
export function argsFor(schema: Obj, ctx: ArgContext): Obj {
  const props = isObj(schema.properties) ? schema.properties : {};
  const required = Array.isArray(schema.required) ? schema.required.map(String) : [];
  const out: Obj = {};
  required.forEach((key, i) => {
    out[key] = valueFor(key, isObj(props[key]) ? props[key] : {}, ctx, i);
  });
  return out;
}

export interface BadArgs {
  label: string;
  args: Json;
}

/** Arguments a correct server must refuse with isError (2025-11-25) or -32602. */
export function badArgsFor(schema: Obj, ctx: ArgContext): BadArgs[] {
  const props = isObj(schema.properties) ? schema.properties : {};
  const required = Array.isArray(schema.required) ? schema.required.map(String) : [];
  const good = argsFor(schema, ctx);
  const out: BadArgs[] = [{ label: 'arguments not an object', args: ['not', 'an', 'object'] }];
  for (const key of required) {
    const { [key]: _dropped, ...rest } = good;
    out.push({ label: `missing required "${key}"`, args: rest });
  }
  const first = Object.keys(props)[0];
  if (first !== undefined) {
    const t = isObj(props[first]) ? props[first].type : undefined;
    out.push({
      label: `"${first}" of the wrong type`,
      args: { ...good, [first]: t === 'string' ? 42 : 'x' },
    });
  }
  if (schema.additionalProperties === false) {
    out.push({ label: 'unknown property', args: { ...good, qa_unknown_property: 1 } });
  }
  return out;
}

/** A bad-args call was refused properly: a tool error, or an InvalidParams error. */
export function refused(msg: unknown): boolean {
  if (errorCode(msg) === -32602) return true;
  const r = resultOf(msg);
  return r !== null && r.isError === true;
}
