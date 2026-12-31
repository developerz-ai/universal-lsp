#!/usr/bin/env bun
/**
 * Package-manager manifests for one release, rendered from the sums of its archives. Each is a file
 * of the release under its own name, and made before release.yml signs: so it is itself in the
 * signed SHA256SUMS, and nobody can change a line of it on the release page unseen.
 *
 *   packaging/homebrew/ulsp.rb.tmpl        → <out>/ulsp.rb
 *   packaging/scoop/ulsp.json.tmpl         → <out>/ulsp.json
 *   packaging/winget/<id>.*.yaml.tmpl      → <out>/<id>.*.yaml
 *   packaging/mcp/server.json.tmpl         → <out>/server.json, for the MCP registry
 *
 * Two placeholders: `{{version}}` (X.Y.Z, no v) and `{{sha256:<asset>}}`, the
 * asset's line in the sums. A sum the release lacks, or any `{{…}}` left after
 * rendering, fails the run: a manifest with a wrong hash installs nothing, and
 * one with a literal placeholder is found by a user, not by us.
 *
 *   bun run scripts/release/manifests.ts --version 0.1.0 --sums SHA256SUMS --out manifests
 */
import { mkdirSync, readdirSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';

export const MANIFEST_DIRS = ['homebrew', 'scoop', 'winget', 'mcp'] as const;

/** `sha256sum` output → asset name → hash. Refuses a line it cannot read. */
export function parseSums(text: string): Map<string, string> {
  const sums = new Map<string, string>();
  for (const [i, line] of text.split('\n').entries()) {
    if (line.trim() === '') continue;
    const m = line.match(/^([0-9a-f]{64}) [ *](.+)$/);
    if (!m)
      throw new Error(`manifests: SHA256SUMS line ${i + 1} is not '<sha256>  <file>': ${line}`);
    sums.set(m[2] as string, m[1] as string);
  }
  return sums;
}

/** One template with its placeholders filled; `name` is for errors only. */
export function render(
  name: string,
  template: string,
  version: string,
  sums: Map<string, string>,
): string {
  const out = template
    .replaceAll('{{version}}', version)
    .replace(/\{\{sha256:([^}]+)\}\}/g, (_, asset: string) => {
      const sum = sums.get(asset);
      if (!sum)
        throw new Error(
          `manifests: ${name} needs the sha256 of ${asset}, and SHA256SUMS has no line for it`,
        );
      return sum;
    });
  const left = out.match(/\{\{[^}]*\}\}/);
  if (left)
    throw new Error(
      `manifests: ${name} has an unknown placeholder ${left[0]} — use {{version}} or {{sha256:<asset>}}`,
    );
  return out;
}

export interface ManifestInput {
  version: string;
  sums: string;
  out: string;
  root?: string;
}

/** Renders every template; returns the written paths. */
export async function renderManifests(input: ManifestInput): Promise<string[]> {
  const root = input.root ?? REPO_ROOT;
  if (!/^\d+\.\d+\.\d+$/.test(input.version)) {
    throw new Error(
      `manifests: --version '${input.version}' is not X.Y.Z (pass the tag without its v)`,
    );
  }
  const sums = parseSums(await Bun.file(input.sums).text());
  const written: string[] = [];
  mkdirSync(input.out, { recursive: true });
  for (const dir of MANIFEST_DIRS) {
    const templates = readdirSync(join(root, 'packaging', dir)).filter((f) => f.endsWith('.tmpl'));
    if (templates.length === 0) throw new Error(`manifests: packaging/${dir} has no .tmpl files`);
    for (const file of templates) {
      const name = `packaging/${dir}/${file}`;
      const text = render(name, await Bun.file(join(root, name)).text(), input.version, sums);
      if (file.endsWith('.json.tmpl')) JSON.parse(text);
      if (file.endsWith('.yaml.tmpl')) Bun.YAML.parse(text);
      const path = join(input.out, file.slice(0, -'.tmpl'.length));
      if (written.includes(path)) throw new Error(`manifests: two templates make ${path}`);
      await Bun.write(path, text);
      written.push(path);
    }
  }
  return written;
}

if (import.meta.main) {
  const arg = (flag: string): string => {
    const at = process.argv.indexOf(flag);
    const value = at === -1 ? undefined : process.argv[at + 1];
    if (!value) throw new Error(`manifests: ${flag} <value> is required`);
    return value;
  };
  const written = await renderManifests({
    version: arg('--version'),
    sums: arg('--sums'),
    out: arg('--out'),
  });
  for (const path of written) console.log(path);
}
