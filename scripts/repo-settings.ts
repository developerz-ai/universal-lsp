#!/usr/bin/env bun
/**
 * The repository's public face (description, homepage, topics) and the two merge
 * settings the release automation depends on live in GitHub's settings, where no
 * PR reviews them. The intended values are written once, in the "Repo settings"
 * section of docs/engine/releasing.md; this compares the live repository to that
 * list. It only reads: applying a change is a maintainer's `gh repo edit`.
 *
 *   bun run scripts/repo-settings.ts --check
 */
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';

export const SETTINGS_DOC = 'docs/engine/releasing.md';
export const REPO = 'developerz-ai/universal-lsp';

export class RepoSettingsError extends Error {}

export interface RepoSettings {
  description: string;
  homepage: string;
  topics: string[];
  has_discussions: boolean;
  allow_squash_merge: boolean;
  squash_merge_commit_title: string;
}

const KEYS: Array<keyof RepoSettings> = [
  'description',
  'homepage',
  'topics',
  'has_discussions',
  'allow_squash_merge',
  'squash_merge_commit_title',
];

/** The JSON block under `## Repo settings`, checked against GitHub's own limits. */
export function intendedSettings(doc: string): RepoSettings {
  const section = doc.split(/^## Repo settings$/m)[1]?.split(/^## /m)[0];
  if (section === undefined) {
    throw new RepoSettingsError(`${SETTINGS_DOC}: no "## Repo settings" section`);
  }
  const block = section.match(/```json\n([\s\S]*?)\n```/)?.[1];
  if (block === undefined) {
    throw new RepoSettingsError(`${SETTINGS_DOC}: "Repo settings" holds no \`\`\`json block`);
  }
  const settings = JSON.parse(block) as RepoSettings;
  const keys = Object.keys(settings).sort().join();
  if (keys !== [...KEYS].sort().join()) {
    throw new RepoSettingsError(
      `${SETTINGS_DOC}: "Repo settings" lists [${keys}], expected exactly [${[...KEYS].sort().join()}]`,
    );
  }
  if (settings.description.length > 350) {
    throw new RepoSettingsError(
      `${SETTINGS_DOC}: description is ${settings.description.length} characters; GitHub allows 350`,
    );
  }
  if (settings.topics.length > 20) {
    throw new RepoSettingsError(
      `${SETTINGS_DOC}: ${settings.topics.length} topics; GitHub allows 20`,
    );
  }
  for (const topic of settings.topics) {
    if (!/^[a-z0-9][a-z0-9-]{0,49}$/.test(topic)) {
      throw new RepoSettingsError(
        `${SETTINGS_DOC}: topic "${topic}" is not lowercase letters, digits and hyphens (50 at most)`,
      );
    }
  }
  return settings;
}

/** One line per setting whose live value differs. Topics compare as a set. */
export function settingsDrift(want: RepoSettings, live: Partial<RepoSettings>): string[] {
  const shown = (value: unknown) =>
    Array.isArray(value) ? [...value].sort().join(' ') : JSON.stringify(value ?? null);
  return KEYS.filter((key) => shown(want[key]) !== shown(live[key])).map(
    (key) => `${key}: live is ${shown(live[key])}, intended is ${shown(want[key])}`,
  );
}

if (import.meta.main) {
  if (!process.argv.includes('--check')) {
    fail('repo-settings: pass --check. It compares and never writes.');
    process.exit(2);
  }
  const want = intendedSettings(await Bun.file(`${REPO_ROOT}/${SETTINGS_DOC}`).text());
  const res = await run(['gh', 'api', `repos/${REPO}`]);
  if (res.code !== 0) {
    fail(`gh api repos/${REPO} exited ${res.code}: ${res.stderr.trim()}`);
    process.exit(1);
  }
  const live = JSON.parse(res.stdout) as Partial<RepoSettings>;
  if (live.allow_squash_merge === undefined) {
    fail(
      `gh api repos/${REPO} returned no merge settings: GitHub shows them only to a token with push access. Run as a maintainer.`,
    );
    process.exit(1);
  }
  const drift = settingsDrift(want, live);
  for (const line of drift) fail(line);
  if (drift.length > 0) {
    console.error(
      `\n${drift.length} setting(s) differ from ${SETTINGS_DOC} § Repo settings. Apply the list (that section has the commands) or change it in a PR.`,
    );
    process.exit(1);
  }
  ok(`${REPO}: description, homepage, topics and merge settings match ${SETTINGS_DOC}`);
}
