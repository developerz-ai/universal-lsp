import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';
import {
  environmentDrift,
  intendedSettings,
  missingSecrets,
  REQUIRED_SECRETS,
  type RepoSettings,
  RepoSettingsError,
  SETTINGS_DOC,
  type SecuritySettings,
  securityDrift,
  settingsDrift,
} from './repo-settings.ts';

const security: SecuritySettings = {
  vulnerability_alerts: true,
  automated_security_fixes: true,
  private_vulnerability_reporting: true,
  secret_scanning: true,
  secret_scanning_push_protection: true,
  code_scanning: ['actions', 'javascript-typescript'],
};
const want: RepoSettings = {
  description: 'd',
  homepage: 'https://example.test',
  topics: ['lsp', 'mcp'],
  has_discussions: true,
  allow_squash_merge: true,
  squash_merge_commit_title: 'PR_TITLE',
  security,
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

  it('wants what finds a hole for nothing: alerts, their fixes, secret and code scanning', async () => {
    const real = intendedSettings(await Bun.file(`${REPO_ROOT}/${SETTINGS_DOC}`).text());
    const { code_scanning: languages, ...switches } = real.security;
    expect(Object.values(switches)).toEqual([true, true, true, true, true]);
    // The workflows hold the signing key and the scripts run beside it.
    for (const language of ['actions', 'javascript-typescript'])
      expect(languages).toContain(language);
  });

  it('refuses a security list with a key missing or unknown', () => {
    const { secret_scanning: _, ...missing } = security;
    for (const wrong of [undefined, missing, { ...security, dependabot: true }])
      expect(() => intendedSettings(doc({ ...want, security: wrong }))).toThrow(/expected exactly/);
  });

  it('names each security setting that is off, with the command that turns it on', () => {
    expect(securityDrift(security, security)).toEqual([]);
    // GitHub names JavaScript three times, and in an order of its own.
    const said = ['typescript', 'javascript-typescript', 'javascript', 'actions'];
    expect(securityDrift(security, { ...security, code_scanning: said })).toEqual([]);
    const off = securityDrift(security, {
      ...security,
      vulnerability_alerts: false,
      code_scanning: [],
    });
    expect(off).toEqual([
      'security.vulnerability_alerts: live is false, intended is true. ' +
        'Fix: gh api -X PUT repos/developerz-ai/universal-lsp/vulnerability-alerts',
      'security.code_scanning: live is nothing, intended is actions javascript-typescript. ' +
        'Fix: gh api -X PATCH repos/developerz-ai/universal-lsp/code-scanning/default-setup ' +
        "-f state=configured -f query_suite=default -f 'languages[]=actions' " +
        "-f 'languages[]=javascript-typescript'",
    ]);
    // Every switch has its command.
    const none = { ...security, code_scanning: [] as string[] };
    for (const key of Object.keys(security) as Array<keyof SecuritySettings>)
      if (key !== 'code_scanning') none[key] = false;
    for (const line of securityDrift(security, none)) expect(line).toContain('. Fix: gh api -X P');
  });

  it('names each required secret the repository cannot see', () => {
    expect(missingSecrets(['OTHER'])).toEqual(['ULSP_MINISIGN_KEY']);
    expect(missingSecrets([...REQUIRED_SECRETS])).toEqual([]);
  });

  it('requires exactly the secrets the workflows and the runbook call required', async () => {
    const workflows = await Promise.all(
      ['release.yml'].map((f) => Bun.file(`${REPO_ROOT}/.github/workflows/${f}`).text()),
    );
    const runbook = await Bun.file(`${REPO_ROOT}/${SETTINGS_DOC}`).text();
    const documented = [...runbook.matchAll(/^- \*\*`([A-Z_]+)` \(required\)\.\*\*/gm)].map(
      (m) => m[1],
    );
    expect(documented.sort()).toEqual([...REQUIRED_SECRETS].sort());
    for (const name of REQUIRED_SECRETS) {
      expect(workflows.some((w) => w.includes(`secrets.${name}`))).toBe(true);
    }
  });

  it('wants npm-publish to exist and admit v* tags, nothing else', () => {
    expect(environmentDrift(true, [{ name: 'v*', type: 'tag' }])).toEqual([]);
    expect(environmentDrift(undefined, [])[0]).toContain('--create-npm-environment');
    expect(environmentDrift(false, [])).toEqual([
      'environment npm-publish: admits [any ref], intended is exactly tag:v*',
    ]);
    expect(
      environmentDrift(true, [
        { name: 'v*', type: 'tag' },
        { name: 'main', type: 'branch' },
      ]),
    ).toEqual([
      'environment npm-publish: admits [branch:main, tag:v*], intended is exactly tag:v*',
    ]);
  });

  it('the environment the npm job deploys to is the one checked here', async () => {
    const release = await Bun.file(`${REPO_ROOT}/.github/workflows/release.yml`).text();
    expect(release).toContain(`name: npm-publish\n`);
  });
});
