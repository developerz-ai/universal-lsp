/**
 * Every method and tool ulsp registers is on the request allowlist.
 *
 * WHY THIS IS MECHANICAL: a crash file says which request was running, and a
 * report keeps that name only when engine/src/core/allowlist.cpp lists it: a
 * name is shareable because this repository wrote it down, never for its shape.
 * A method registered without being listed would vanish from every crash report.
 *
 * SCANNED: engine/src/**\/*.cpp for add_request, add_notification,
 * add_document_request and add_workspace_request with a literal name (or a
 * `for (... : {"a", "b"})` list of them), and `.name = "x"` of MCP tools.
 */
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';

export const name = 'request-names';
export const describe = 'every registered LSP/MCP method and MCP tool is on the request allowlist';

const ALLOWLIST = 'engine/src/core/allowlist.cpp';
const REGISTER = String.raw`\b(?:add_request|add_notification|add_document_request|add_workspace_request)\(`;

/** The names `source` registers. */
export function registeredNames(source: string): string[] {
  const names: string[] = [];
  const direct = new RegExp(String.raw`${REGISTER}\s*(?:[\w.>-]+,\s*)?"([^"]+)"`, 'g');
  for (const m of source.matchAll(direct)) names.push(m[1] as string);
  const looped = new RegExp(
    String.raw`for\s*\([^:;]*:\s*\{([^}]*)\}\s*\)\s*\{[^}]*?${REGISTER}`,
    'g',
  );
  for (const m of source.matchAll(looped)) {
    for (const literal of (m[1] as string).matchAll(/"([^"]+)"/g)) names.push(literal[1] as string);
  }
  for (const m of source.matchAll(/\.name\s*=\s*"([^"]+)"/g)) names.push(m[1] as string);
  return names;
}

function listed(text: string): Set<string> {
  const begin = text.indexOf('request-names: begin');
  const end = text.indexOf('request-names: end');
  if (begin < 0 || end < begin)
    throw new Error(`${ALLOWLIST}: no request-names: begin/end markers`);
  return new Set([...text.slice(begin, end).matchAll(/"([^"]+)"/g)].map((m) => m[1] as string));
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const allowed = listed(await Bun.file(`${root}/${ALLOWLIST}`).text());
  const findings: Finding[] = [];
  let registrations = 0;
  for (const file of [...new Glob('engine/src/**/*.cpp').scanSync({ cwd: root })].sort()) {
    const text = await Bun.file(`${root}/${file}`).text();
    // MCP tool names live in engine/src/mcp only; `.name =` elsewhere is something else.
    const names = registeredNames(
      file.startsWith('engine/src/mcp/') ? text : text.replace(/\.name\s*=/g, ''),
    );
    registrations += names.length;
    for (const missing of names.filter((n) => !allowed.has(n))) {
      const line = text.slice(0, text.indexOf(`"${missing}"`)).split('\n').length;
      findings.push({
        file,
        line,
        message:
          `'${missing}' is registered but not in ${ALLOWLIST}: a crash file names it as ` +
          '`request`, and a report drops what the list lacks. Add it there.',
      });
    }
  }
  if (registrations === 0 && allowed.size > 0 && root === REPO_ROOT) {
    findings.push({
      file: ALLOWLIST,
      line: 1,
      message: 'no registration found: the scan is broken',
    });
  }
  return findings;
}
