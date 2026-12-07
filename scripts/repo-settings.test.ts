import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';
import {
  intendedSettings,
  type RepoSettings,
  RepoSettingsError,
  SETTINGS_DOC,
  settingsDrift,
} from './repo-settings.ts';

const want: RepoSettings = {
  description: 'd',
  homepage: 'https://example.test',
  topics: ['lsp', 'mcp'],
  has_discussions: true,
  allow_squash_merge: true,
  squash_merge_commit_title: 'PR_TITLE',
};
const doc = (settings: unknown) =>
  `# Releasing\n\n## Repo settings\n\nprose\n\n\`\`\`json\n${JSON.stringify(settings, null, 2)}\n\`\`\`\n\n## Next\n\n\`\`\`json\n{"not": "this one"}\n\`\`\`\n`;

describe('repo settings', () => {
  it('the list in the runbook parses and fits GitHub’s limits', async () => {
    const real = intendedSettings(await Bun.file(`${REPO_ROOT}/${SETTINGS_DOC}`).text());
    expect(real.description.length).toBeGreaterThan(50);
    expect(real.topics.length).toBeGreaterThan(5);
    expect([...real.topics].sort()).toEqual(real.topics);
    // The release PR's changelog depends on it: the checked title is the commit subject.
    expect(real.squash_merge_commit_title).toBe('PR_TITLE');
    expect(real.allow_squash_merge).toBe(true);
  });

  it('reads the JSON block of its own section, not a later one', () => {
    expect(intendedSettings(doc(want))).toEqual(want);
  });

  it('refuses a list GitHub would refuse, or one with a missing or unknown key', () => {
    expect(() => intendedSettings('# Releasing\n')).toThrow(RepoSettingsError);
    expect(() => intendedSettings('## Repo settings\n\nno block\n')).toThrow(/no ```json block/);
    expect(() => intendedSettings(doc({ ...want, description: 'x'.repeat(351) }))).toThrow(
      /351 characters; GitHub allows 350/,
    );
    expect(() => intendedSettings(doc({ ...want, topics: ['Not-Lower'] }))).toThrow(/Not-Lower/);
    const topics = Array.from({ length: 21 }, (_, i) => `t${i}`);
    expect(() => intendedSettings(doc({ ...want, topics }))).toThrow(/21 topics/);
    expect(() => intendedSettings(doc({ ...want, has_wiki: false }))).toThrow(/expected exactly/);
    const { homepage: _, ...missing } = want;
    expect(() => intendedSettings(doc(missing))).toThrow(/expected exactly/);
  });

  it('reports nothing when the live repository matches, whatever the topic order', () => {
    expect(settingsDrift(want, { ...want, topics: ['mcp', 'lsp'] })).toEqual([]);
  });

  it('names each setting that differs, with both values', () => {
    expect(
      settingsDrift(want, {
        ...want,
        homepage: undefined,
        topics: ['lsp'],
        squash_merge_commit_title: 'COMMIT_OR_PR_TITLE',
      }),
    ).toEqual([
      'homepage: live is null, intended is "https://example.test"',
      'topics: live is lsp, intended is lsp mcp',
      'squash_merge_commit_title: live is "COMMIT_OR_PR_TITLE", intended is "PR_TITLE"',
    ]);
  });
});
