/**
 * A workspace's languages are the official ones PLUS what its `ulsp.lock`
 * installs (ADR 0018, amendment 2026-12-20). Code that answers for a workspace
 * reads ITS registry — the snapshot's (`IndexSnapshot::languages`), the open
 * document's (`DocView::registry`), the language's own rules
 * (`Language::type_rules`, `::completion`) — never the process-wide one. A
 * lookup through `LanguageRegistry::builtin()` or the official-only type
 * tables does not fail for an installed language: it silently answers nothing
 * (its imports resolve nowhere, its types are never inferred).
 *
 * SCANNED: C/C++ sources under engine/, analysis/, daemon/, cli/, comments
 * stripped. ALLOWED: the definitions, and the few places that pick the
 * official languages a workspace's are built on.
 *
 * Fix: take the registry from the snapshot, the document or the caller.
 */
import { REPO_ROOT } from '../lib/git.ts';
import type { Finding } from '../lib/guard.ts';
import { sourceTree } from '../lib/source-tree.ts';
import { stripComments } from './no-subprocess.ts';

const SCAN = '{engine,analysis,daemon,cli}/**/*.{c,cc,cpp,h,hpp}';

export const ALLOWED = [
  // Definitions and declarations.
  'analysis/include/analysis/official_languages.hpp',
  'analysis/include/analysis/parse/language_registry.hpp',
  'analysis/include/analysis/types/rule_index.hpp',
  'analysis/include/analysis/types/rules.hpp',
  'analysis/src/grammars/',
  'analysis/src/parse/language_registry.cpp',
  // The base every hosted workspace's languages extend (session::languages).
  'engine/src/session/host_state.cpp',
  // The base the batch CLI's workspace languages extend.
  'engine/src/cli/session.cpp',
  // `ulsp plugin install` builds what `ulsp serve` would, to refuse a clash first.
  'engine/src/install/plugin_install.cpp',
  // `ulsp report` names official languages only: an installed one's id is the user's.
  'engine/src/report/report.cpp',
];

const OFFICIAL_ONLY =
  /(LanguageRegistry::builtin\b|\b(?:has_)?builtin_(?:rule_index|type_rules)\b|\bofficial_language\s*\(|\bfind_official_row\b)/;

export const name = 'workspace-languages';
export const describe =
  "a language is looked up in the workspace's registry, never the official-only one (ADR 0018)";

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const tree = sourceTree(root);
  const findings: Finding[] = [];
  for (const rel of tree.files(SCAN)) {
    if (
      ALLOWED.some(
        (allowed) => rel === allowed || (allowed.endsWith('/') && rel.startsWith(allowed)),
      )
    ) {
      continue;
    }
    const code = stripComments(tree.text(rel));
    code.forEach((line, index) => {
      const match = OFFICIAL_ONLY.exec(line);
      if (!match) return;
      findings.push({
        file: rel,
        line: index + 1,
        message:
          `\`${match[1]}\` knows the official languages only: an installed plugin's language ` +
          "is missing there, and its answers silently empty. Read the workspace's registry " +
          '(IndexSnapshot::languages, DocView::registry, Language::type_rules). ' +
          'Guard: scripts/lint/workspace-languages.ts',
      });
    });
  }
  return findings;
}
