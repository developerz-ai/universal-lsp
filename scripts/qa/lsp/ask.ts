/**
 * ulsp's side of `bin/qa scip`: one runner-mode LSP server over the scratch copy,
 * settled, then `textDocument/documentSymbol` per SCIP document (the definitions
 * it reports) and `textDocument/definition` at each sampled reference start.
 */
import { join } from 'node:path';

import { ulspBin } from '../lib/paths.ts';
import { QaError } from '../lib/stats.ts';
import { languageOf } from '../lib/workspace.ts';
import { type Encoding, lspEncoding, type ScipIndex } from '../scip-decode.ts';
import type { Answers, TruthRef } from '../scip-score.ts';
import { LspClient } from './client.ts';

const uriOf = (root: string, path: string) => Bun.pathToFileURL(join(root, path)).href;

interface Position {
  line: number;
  character: number;
}
interface LspLocation {
  uri?: string;
  targetUri?: string;
  range?: { start: Position };
  targetSelectionRange?: { start: Position };
}
interface DocSymbol {
  selectionRange?: { start: Position };
  location?: { range: { start: Position } };
  children?: DocSymbol[];
}

/** `line:character` of each symbol's name start (selectionRange), children included. */
function symbolStarts(syms: DocSymbol[], out: string[] = []): string[] {
  for (const s of syms) {
    const at = s.selectionRange?.start ?? s.location?.range.start;
    if (at) out.push(`${at.line}:${at.character}`);
    symbolStarts(s.children ?? [], out);
  }
  return out;
}

/**
 * Each location as `path:line:character`, the path relative to `root`. A
 * location outside the scratch tree stays an answer under its full URI: it can
 * match no definition site, so a reply of only such locations counts against
 * precision instead of vanishing. Precision is per reply: a reply holding any
 * correct target earns credit, extra locations included (scripts/qa/scip-score.ts).
 */
export function answerLocations(root: string, locs: LspLocation[]): string[] {
  const prefix = `${Bun.pathToFileURL(root).href}/`;
  return locs.flatMap((l) => {
    const uri = l.targetUri ?? l.uri;
    const at = (l.targetSelectionRange ?? l.range)?.start;
    if (!uri || !at) return [];
    const path = uri.startsWith(prefix) ? decodeURIComponent(uri.slice(prefix.length)) : uri;
    return [`${path}:${at.line}:${at.character}`];
  });
}

/** ulsp's answers over LSP: documentSymbol per file, definition per sampled reference. */
export async function ask(
  root: string,
  cacheHome: string,
  idx: ScipIndex,
  refs: TruthRef[],
  unspecified?: Encoding,
) {
  const encoding = lspEncoding(idx.documents, unspecified);
  await using lsp = new LspClient([ulspBin(), 'serve', '--lsp', '--no-daemon'], root, {
    XDG_CACHE_HOME: cacheHome,
  });
  const init = await lsp.request('initialize', {
    processId: process.pid,
    rootUri: Bun.pathToFileURL(root).href,
    workspaceFolders: [{ uri: Bun.pathToFileURL(root).href, name: 'qa' }],
    capabilities: {
      general: { positionEncodings: [encoding] },
      textDocument: { documentSymbol: { hierarchicalDocumentSymbolSupport: true } },
    },
  });
  const negotiated = (init as { capabilities?: { positionEncoding?: string } })?.capabilities
    ?.positionEncoding;
  if (negotiated !== encoding)
    throw new QaError(`ulsp negotiated ${negotiated}, the SCIP index is ${encoding}`);
  lsp.notify('initialized', {});
  // Answer from the whole index, not a half-built one: settle until it says so.
  for (let i = 0; ; i++) {
    const r = (await lsp.request('ulsp/settle', { timeoutMs: 60_000 }, 120_000)) as {
      settled?: boolean;
    };
    if (r?.settled) break;
    if (i === 20) throw new QaError('ulsp/settle never finished: the index did not settle');
  }
  const definitions: string[] = [];
  for (const d of idx.documents) {
    const uri = uriOf(root, d.path);
    const text = await Bun.file(join(root, d.path)).text();
    lsp.notify('textDocument/didOpen', {
      textDocument: { uri, languageId: languageOf(d.path) ?? '', version: 1, text },
    });
    const syms = ((await lsp.request('textDocument/documentSymbol', {
      textDocument: { uri },
    })) ?? []) as DocSymbol[];
    for (const at of new Set(symbolStarts(syms))) definitions.push(`${d.path}:${at}`);
  }
  const references: Answers['references'] = [];
  for (const r of refs) {
    const res = await lsp.request('textDocument/definition', {
      textDocument: { uri: uriOf(root, r.path) },
      position: { line: r.line, character: r.character },
    });
    const locs = (Array.isArray(res) ? res : res ? [res] : []) as LspLocation[];
    references.push({ ref: r, answers: answerLocations(root, locs) });
  }
  await lsp.shutdown();
  return { definitions, references, encoding };
}
