#!/usr/bin/env bun
/**
 * The repository's public face (description, homepage, topics) and the two merge
 * settings the release automation depends on live in GitHub's settings, where no
 * PR reviews them. The intended values are written once, in the "Repo settings"
 * section of docs/engine/releasing.md; this compares the live repository to that
 * list. It also checks what a release cannot run without and no PR can show:
 * the secret `sign` uses (by name; values are never readable), that Actions may
 * open pull requests (release-please acts with GITHUB_TOKEN), and the
 * `npm-publish` environment, restricted to `v*` tags, that npm trusted publishing
 * is bound to.
 *
 *   bun run scripts/repo-settings.ts --check                    reads, never writes
 *   bun run scripts/repo-settings.ts --create-npm-environment   creates npm-publish
 */
import { cli, usageExit } from './lib/cli.ts';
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

/**
 * Secrets the release fails without (docs/engine/releasing.md, One-time
 * repository setup). The only one: the minisign key `sign` uses. Releases run on
 * GITHUB_TOKEN and npm on trusted publishing, so nothing else is stored.
 */
export const REQUIRED_SECRETS = ['ULSP_MINISIGN_KEY'];

/** The required secrets absent from `visible` (repository + granted organisation secrets). */
export function missingSecrets(visible: string[], required: string[] = REQUIRED_SECRETS): string[] {
  return required.filter((name) => !visible.includes(name));
}

/** The environment npm trusted publishing is bound to, and the one ref pattern it admits. */
export const NPM_ENVIRONMENT = 'npm-publish';
export const NPM_TAG_PATTERN = 'v*';

export interface EnvironmentPolicy {
  name: string;
  type?: string;
}

/**
 * What is wrong with the live `npm-publish` environment: `custom` is its
 * deployment_branch_policy.custom_branch_policies (undefined when the environment
 * does not exist), `policies` its deployment branch/tag policies.
 */
export function environmentDrift(
  custom: boolean | undefined,
  policies: EnvironmentPolicy[],
): string[] {
  if (custom === undefined) {
    return [
      `environment ${NPM_ENVIRONMENT}: missing. Create it: bun run scripts/repo-settings.ts --create-npm-environment`,
    ];
  }
  const shown = policies.map((p) => `${p.type ?? 'branch'}:${p.name}`).sort();
  if (!custom || shown.join() !== `tag:${NPM_TAG_PATTERN}`) {
    return [
      `environment ${NPM_ENVIRONMENT}: admits [${custom ? shown.join(', ') : 'any ref'}], intended is exactly tag:${NPM_TAG_PATTERN}`,
    ];
  }
  return [];
}

/** One line per setting whose live value differs. Topics compare as a set. */
export function settingsDrift(want: RepoSettings, live: Partial<RepoSettings>): string[] {
  const shown = (value: unknown) =>
    Array.isArray(value) ? [...value].sort().join(' ') : JSON.stringify(value ?? null);
  return KEYS.filter((key) => shown(want[key]) !== shown(live[key])).map(
    (key) => `${key}: live is ${shown(live[key])}, intended is ${shown(want[key])}`,
  );
}

/** `gh api <args>`, parsed; a failure names the call and exits. */
async function ghApi(args: string[]): Promise<unknown> {
  const res = await run(['gh', 'api', ...args]);
  if (res.code !== 0) {
    fail(`gh api ${args.join(' ')} exited ${res.code}: ${res.stderr.trim()}`);
    process.exit(1);
  }
  return res.stdout.trim() === '' ? null : JSON.parse(res.stdout);
}

/** The live environment as environmentDrift reads it; a 404 is "missing", nothing else is. */
async function liveEnvironment(): Promise<[boolean | undefined, EnvironmentPolicy[]]> {
  const path = `repos/${REPO}/environments/${NPM_ENVIRONMENT}`;
  const res = await run(['gh', 'api', path]);
  if (res.code !== 0) {
    if (res.stderr.includes('HTTP 404')) return [undefined, []];
    fail(`gh api ${path} exited ${res.code}: ${res.stderr.trim()}`);
    process.exit(1);
  }
  const env = JSON.parse(res.stdout) as {
    deployment_branch_policy: { custom_branch_policies: boolean } | null;
  };
  const custom = env.deployment_branch_policy?.custom_branch_policies ?? false;
  if (!custom) return [false, []];
  const listed = (await ghApi([`${path}/deployment-branch-policies`])) as {
    branch_policies: EnvironmentPolicy[];
  };
  return [true, listed.branch_policies];
}

/** Writes: the environment, restricted to `v*` tags. Idempotent. */
async function createNpmEnvironment(): Promise<void> {
  const path = `repos/${REPO}/environments/${NPM_ENVIRONMENT}`;
  await ghApi([
    '-X',
    'PUT',
    path,
    '-F',
    'deployment_branch_policy[protected_branches]=false',
    '-F',
    'deployment_branch_policy[custom_branch_policies]=true',
  ]);
  const [, policies] = await liveEnvironment();
  if (!policies.some((p) => p.name === NPM_TAG_PATTERN && p.type === 'tag')) {
    await ghApi([
      '-X',
      'POST',
      `${path}/deployment-branch-policies`,
      '-f',
      `name=${NPM_TAG_PATTERN}`,
      '-f',
      'type=tag',
    ]);
  }
  ok(`${REPO}: environment ${NPM_ENVIRONMENT} admits tag:${NPM_TAG_PATTERN}`);
}

if (import.meta.main) {
  const usage = 'bun run scripts/repo-settings.ts --check | --create-npm-environment';
  const { switches } = cli({
    usage,
    about: `Compare the live GitHub settings with ${SETTINGS_DOC} (read-only), or create the npm environment.`,
    switches: ['--check', '--create-npm-environment'],
  });
  if (switches.size !== 1) usageExit('pass one of the two flags', usage);
  if (switches.has('--create-npm-environment')) {
    await createNpmEnvironment();
    process.exit(0);
  }
  const want = intendedSettings(await Bun.file(`${REPO_ROOT}/${SETTINGS_DOC}`).text());
  const live = (await ghApi([`repos/${REPO}`])) as Partial<RepoSettings>;
  if (live.allow_squash_merge === undefined) {
    fail(
      `gh api repos/${REPO} returned no merge settings: GitHub shows them only to a token with push access. Run as a maintainer.`,
    );
    process.exit(1);
  }
  const secrets: string[] = [];
  for (const path of [
    `repos/${REPO}/actions/secrets`,
    `repos/${REPO}/actions/organization-secrets`,
  ]) {
    const list = (await ghApi([path, '--paginate', '--jq', '[.secrets[].name]'])) as string[];
    secrets.push(...list);
  }
  const actions = (await ghApi([`repos/${REPO}/actions/permissions/workflow`])) as {
    can_approve_pull_request_reviews: boolean;
  };
  const drift = [
    ...settingsDrift(want, live),
    ...missingSecrets(secrets).map(
      (name) =>
        `secret ${name}: not visible to ${REPO} (neither a repository secret nor a granted organisation secret)`,
    ),
    ...(actions.can_approve_pull_request_reviews
      ? []
      : [
          'actions: "Allow GitHub Actions to create and approve pull requests" is off, so release-please cannot open the release PR. Turn it on: gh api -X PUT repos/' +
            `${REPO}/actions/permissions/workflow -F can_approve_pull_request_reviews=true`,
        ]),
    ...environmentDrift(...(await liveEnvironment())),
  ];
  for (const line of drift) fail(line);
  if (drift.length > 0) {
    console.error(
      `\n${drift.length} setting(s) differ from ${SETTINGS_DOC} § Repo settings and § One-time repository setup. Apply the list (those sections have the commands) or change it in a PR.`,
    );
    process.exit(1);
  }
  ok(
    `${REPO}: description, homepage, topics, merge settings, release secret, Actions PR permission and ${NPM_ENVIRONMENT} match ${SETTINGS_DOC}`,
  );
}
