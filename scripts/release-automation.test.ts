import { describe, expect, it, setDefaultTimeout } from 'bun:test';
import { chmodSync, mkdtempSync, readFileSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import { REPO_ROOT } from './lib/git.ts';

/**
 * How a release is cut, end to end, asserted because it runs unattended and a
 * mistake in it is permanent: conventional PR titles → the release PR
 * (release-please.yml) → a tag and a DRAFT release → release.yml fills the draft
 * and publishes it. Each hand-off below is a place the chain has broken for
 * someone: a tag that triggers nothing, a release visible before its binaries, a
 * prerelease that took "latest".
 */
interface Step {
  id?: string;
  name?: string;
  uses?: string;
  run?: string;
  env?: Record<string, string>;
  with?: Record<string, string>;
}
interface Job {
  permissions?: Record<string, string>;
  steps: Step[];
}
interface Workflow {
  on: Record<string, { branches?: string[]; tags?: string[]; types?: string[] }>;
  permissions?: Record<string, string>;
  jobs: Record<string, Job>;
}
interface Section {
  type: string;
  section: string;
  hidden?: boolean;
}
interface ReleaseConfig {
  'release-type': string;
  'separate-pull-requests': boolean;
  'bump-minor-pre-major': boolean;
  draft: boolean;
  'force-tag-creation': boolean;
  'always-update': boolean;
  'changelog-sections': Section[];
  packages: Record<string, { 'exclude-paths'?: string[]; 'release-as'?: string }>;
}

const read = (path: string) => Bun.file(`${REPO_ROOT}/${path}`).text();
const workflow = async (file: string) =>
  Bun.YAML.parse(await read(`.github/workflows/${file}`)) as Workflow;

const config = (await Bun.file(`${REPO_ROOT}/release-please-config.json`).json()) as ReleaseConfig;
const releasePlease = await workflow('release-please.yml');
const prTitle = await workflow('pr-title.yml');
const release = await workflow('release.yml');

// Runs the workflow's own shell, several times a test: past 5 s on a loaded machine.
setDefaultTimeout(60_000);

describe('release PR workflow', () => {
  const { check, dispatch } = releasePlease.jobs as Record<string, Job>;
  const job = releasePlease.jobs['release-please'] as Job;

  it('runs on main only; write scopes only on the jobs that use them', () => {
    expect(releasePlease.on).toEqual({ push: { branches: ['main'] } });
    expect(releasePlease.permissions).toEqual({ contents: 'read' });
    expect(check?.permissions).toBeUndefined();
    expect(job.permissions).toEqual({
      contents: 'write',
      'pull-requests': 'write',
      issues: 'write',
    });
    expect(dispatch?.permissions).toEqual({ actions: 'write', 'pull-requests': 'read' });
  });

  it('acts with GITHUB_TOKEN: no stored credential, nothing to expire', async () => {
    expect(job.steps).toHaveLength(1);
    expect(job.steps[0]?.uses).toStartWith('googleapis/release-please-action@');
    expect(job.steps[0]?.with).toEqual({
      token: '$' + '{{ github.token }}',
      'config-file': 'release-please-config.json',
      'manifest-file': '.release-please-manifest.json',
    });
    expect(await read('.github/workflows/release-please.yml')).not.toContain('secrets.');
  });

  it('starts what GITHUB_TOKEN cannot: release.yml and images.yml at each tag', () => {
    // A tag made by GITHUB_TOKEN fires no workflow; a dispatch is the documented
    // exception. Without these the tag never becomes a release.
    expect(dispatch?.steps.every((s) => s.uses === undefined)).toBe(true);
    const run = dispatch?.steps.map((s) => s.run ?? '').join('\n') ?? '';
    // A dispatched CI run never attaches to the release PR: its `Aggregate CI` is
    // not the PR's. The PR's own pull_request run is the one, approved below.
    expect(run).not.toContain('gh workflow run ci.yml');
    expect(run).toContain('gh workflow run release.yml --ref "$tag" -f tag="$tag"');
    expect(run).toContain('gh workflow run images.yml --ref "$ULSP_TAG"');
    expect(run).toContain('gh workflow run rust-truth.yml --ref "$ULSP_TAG"');
    expect(run).toContain('for bench in micro.yml perf.yml; do');
    expect(run).toContain('gh workflow run "$bench" --ref "$ULSP_TAG"');
    const needs = (j: Job | undefined) => (j as { needs?: string } | undefined)?.needs;
    expect(needs(dispatch)).toBe('release-please');
  });

  it('dispatch targets exist: each accepts workflow_dispatch', async () => {
    const started = ['release.yml', 'images.yml', 'micro.yml', 'perf.yml'];
    for (const file of [...started, 'rust-truth.yml']) {
      expect(Object.keys((await workflow(file)).on)).toContain('workflow_dispatch');
    }
  });

  it('refuses a stale release-as pin before opening a PR from it, without a write token', () => {
    expect(check?.steps.some((s) => s.run?.includes('scripts/release/release-as-check.ts'))).toBe(
      true,
    );
    expect((job as { needs?: string }).needs).toBe('check');
  });
});

describe('release-please config', () => {
  it('refreshes every open release PR on each push', () => {
    // Both PRs edit neighbouring manifest lines, so merging one conflicts the
    // other. Without this, release-please leaves a PR whose notes did not change
    // as it was, and the second release cannot be merged.
    expect(config['always-update']).toBe(true);
  });

  it('opens a draft with its tag, one PR per product', () => {
    // draft: the release is invisible until release.yml has attached every asset.
    // force-tag-creation: GitHub creates a draft's tag only on publish, and
    // release.yml is dispatched at that tag.
    expect(config.draft).toBe(true);
    expect(config['force-tag-creation']).toBe(true);
    expect(config['separate-pull-requests']).toBe(true);
    expect(config['release-type']).toBe('simple');
  });

  it('never reaches 1.0.0 by accident: before it, a breaking change bumps the minor', () => {
    expect(config['bump-minor-pre-major']).toBe(true);
  });

  it("keeps graph-lite's commits out of the engine's changelog", () => {
    expect(config.packages['.']?.['exclude-paths']).toContain('graph-lite');
    expect(Object.keys(config.packages).sort()).toEqual(['.', 'graph-lite']);
  });

  it('shows features, fixes, performance, reverts and docs; hides the rest', () => {
    const shown = config['changelog-sections'].filter((s) => !s.hidden).map((s) => s.type);
    expect(shown).toEqual(['feat', 'fix', 'perf', 'revert', 'docs']);
  });
});

describe("the release PR's own CI", () => {
  // GitHub holds a pull_request run of a PR GITHUB_TOKEN opened as `action_required`, with
  // no jobs, until someone approves it; a dispatched run never joins the PR's checks. So
  // the required `Aggregate CI` only ever comes from the held run: approve it.
  const dispatch = releasePlease.jobs.dispatch as Job;
  const step = dispatch.steps.find((s) => s.name === "Approve each release PR's held CI") as Step;
  const SHA = 'abc123';

  /** Runs the step against a fake `gh` that lists `runs` at the head; returns its exit code and calls. */
  async function approve(runs: { id: number; path: string; conclusion: string | null }[][]) {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-approve-'));
    const log = join(dir, 'gh.log');
    const count = join(dir, 'listed');
    for (const [i, page] of runs.entries())
      writeFileSync(join(dir, `runs${i}.json`), JSON.stringify({ workflow_runs: page }));
    writeFileSync(
      join(dir, 'gh'),
      [
        '#!/bin/sh',
        `echo "$*" >> "${log}"`,
        `case "$*" in *pulls/*) echo '{"head":{"sha":"${SHA}"}}' ;;`,
        `  *runs\\?*) n=$(cat "${count}" 2>/dev/null || echo 0); echo $((n + 1)) > "${count}"`,
        `    last=${runs.length - 1}; [ "$n" -gt "$last" ] && n=$last; cat "${dir}/runs$n.json" ;;`,
        'esac',
      ].join('\n'),
    );
    writeFileSync(join(dir, 'sleep'), '#!/bin/sh\n');
    for (const bin of ['gh', 'sleep']) chmodSync(join(dir, bin), 0o755);
    const proc = Bun.spawn(['bash', '-c', step.run ?? 'exit 99'], {
      env: {
        PATH: `${dir}:${process.env.PATH}`,
        GH_REPO: 'o/r',
        PRS: JSON.stringify([{ number: 7, headBranchName: 'release-please--x' }]),
      },
      stdout: 'pipe',
      stderr: 'ignore',
    });
    const [code, out] = await Promise.all([proc.exited, new Response(proc.stdout).text()]);
    let calls: string[] = [];
    try {
      calls = readFileSync(log, 'utf8').trim().split('\n');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
    return { code, out, approved: calls.filter((c) => c.startsWith('api -X POST')) };
  }
  const ci = '.github/workflows/ci.yml';
  const title = '.github/workflows/pr-title.yml';

  it('approves every held run at the head, once its CI run exists', async () => {
    const { code, approved } = await approve([
      [],
      [
        { id: 1, path: ci, conclusion: 'action_required' },
        { id: 2, path: title, conclusion: 'action_required' },
      ],
    ]);
    expect(code).toBe(0);
    expect(approved).toEqual([
      'api -X POST repos/o/r/actions/runs/1/approve',
      'api -X POST repos/o/r/actions/runs/2/approve',
    ]);
  });

  it('approves nothing when the run already started', async () => {
    const { code, approved } = await approve([[{ id: 1, path: ci, conclusion: null }]]);
    expect(code).toBe(0);
    expect(approved).toEqual([]);
  });

  it('fails, naming the fix, when no CI run ever appears', async () => {
    const { code, out, approved } = await approve([[{ id: 2, path: title, conclusion: null }]]);
    expect(code).not.toBe(0);
    expect(approved).toEqual([]);
    expect(out).toContain('::error::release PR #7 has no CI run');
    expect(out).toContain('close and reopen');
  });
});

describe('PR title workflow', () => {
  const job = prTitle.jobs.conventional as Job;
  const lint = job.steps[0] as Step;

  it('checks out nothing: it only reads the title', () => {
    expect(Object.keys(prTitle.on)).toEqual(['pull_request']);
    expect(job.steps).toHaveLength(1);
    expect(lint.uses).toStartWith('amannn/action-semantic-pull-request@');
    expect(lint.run).toBeUndefined();
    expect(prTitle.permissions).toEqual({});
    expect(job.permissions).toEqual({ 'pull-requests': 'read' });
  });

  it('re-checks when the title is edited', () => {
    expect(prTitle.on.pull_request?.types).toContain('edited');
  });

  it('accepts exactly the types the changelog knows', () => {
    // A type the title check accepts and the config does not list falls into no
    // section; one the config lists and the check refuses can never be merged.
    const accepted = (lint.with?.types ?? '').split('\n').filter((t) => t !== '');
    expect(accepted.sort()).toEqual(config['changelog-sections'].map((s) => s.type).sort());
  });
});

describe('publishing', () => {
  const publish = release.jobs.publish as Job;
  const step = publish.steps.find((s) => s.name === 'Fill the draft and publish it') as Step;

  /** Runs the publish step against a fake `gh`; returns its exit code and every `gh` call. */
  async function run(tag: string, view: 'draft' | 'published' | 'missing') {
    const dir = mkdtempSync(join(tmpdir(), 'ulsp-publish-'));
    const log = join(dir, 'gh.log');
    const viewed = { draft: 'echo true', published: 'echo false', missing: 'exit 1' }[view];
    writeFileSync(
      join(dir, 'gh'),
      `#!/bin/sh\necho "$*" >> "${log}"\nif [ "$2" = view ]; then ${viewed}; fi\n`,
    );
    chmodSync(join(dir, 'gh'), 0o755);
    await Bun.write(join(dir, 'dist/SHA256SUMS'), 'x');
    await Bun.write(join(dir, 'notes/release-notes.md'), 'x');
    const code = await Bun.spawn(['bash', '-c', step.run ?? 'exit 99'], {
      cwd: dir,
      env: { PATH: `${dir}:${process.env.PATH}`, REF_NAME: tag, REPO: 'o/r' },
      stdout: 'ignore',
      stderr: 'ignore',
    }).exited;
    let calls: string[] = [];
    try {
      calls = readFileSync(log, 'utf8').trim().split('\n');
    } finally {
      rmSync(dir, { recursive: true, force: true });
    }
    return { code, calls, edit: calls.find((c) => c.startsWith('release edit')) ?? '' };
  }

  it('attaches the assets to the draft, then publishes it with the rendered notes', async () => {
    const { code, calls, edit } = await run('v1.2.3', 'draft');
    expect(code).toBe(0);
    expect(calls.map((c) => c.split(' ').slice(0, 2).join(' '))).toEqual([
      'release view',
      'release upload',
      'release edit',
    ]);
    expect(calls[1]).toContain('dist/SHA256SUMS');
    expect(edit).toContain('--notes-file notes/release-notes.md');
    expect(edit).toContain('--draft=false');
    expect(edit).toContain('--title Universal LSP v1.2.3');
    // Nothing creates a release here: release-please opened it.
    expect(step.run).not.toContain('gh release create');
    expect(step.run).not.toContain('--generate-notes');
  });

  it('a stable engine release takes "latest"; a prerelease and graph-lite never do', async () => {
    // `releases/latest/download/install.sh` must always mean the newest stable engine.
    expect((await run('v1.2.3', 'draft')).edit).toEndWith('--draft=false --latest');
    for (const tag of ['v1.2.3-rc.1', 'v1.2.3-beta.2', 'v2.0.0-alpha']) {
      expect((await run(tag, 'draft')).edit).toEndWith('--draft=false --prerelease --latest=false');
    }
    const graphLite = (await run('graph-lite-v0.2.0', 'draft')).edit;
    expect(graphLite).toEndWith('--draft=false --latest=false');
    expect(graphLite).toContain('--title graph-lite v0.2.0');
  });

  it('never touches a release that is already published', async () => {
    const { code, calls } = await run('v1.2.3', 'published');
    expect(code).toBe(1);
    expect(calls).toHaveLength(1);
    expect(step.run).toContain('a published version is never overwritten');
  });

  it('refuses a tag pushed by hand: there is no draft to fill', async () => {
    const { code, calls } = await run('v1.2.3', 'missing');
    expect(code).toBe(1);
    expect(calls).toHaveLength(1);
    expect(step.run).toContain('a release is cut by merging its release PR');
  });

  it('renders the notes in a job without the write token, from the signed checksums', () => {
    const notes = release.jobs.notes as Job;
    expect(notes.permissions).toBeUndefined();
    expect(notes.steps.map((s) => s.run ?? '').join('\n')).toContain(
      'bun run scripts/release/notes.ts --tag "$REF_NAME" --sums signed/SHA256SUMS',
    );
    expect(notes.steps.find((s) => s.with?.name === 'dist-signed')).toBeDefined();
    // And the token-holding job runs nothing from the tree.
    expect(publish.steps.some((s) => s.uses?.startsWith('actions/checkout@'))).toBe(false);
    expect(publish.steps.map((s) => s.run ?? '').join('\n')).not.toMatch(/\bbunx?\s|scripts\//);
  });

  it('checks every tag, engine or graph-lite, against the version in the tree', () => {
    const check = (release.jobs.verify as Job).steps.find((s) =>
      s.run?.includes('scripts/release/version-check.ts --tag "$REF_NAME"'),
    ) as Step & { if?: string };
    expect(check).toBeDefined();
    expect(check.if).toBeUndefined();
  });
});

describe('.github/release.yml (GitHub-generated notes)', () => {
  it('groups by the labels the repo uses, and leaves the release PRs out', async () => {
    const generated = Bun.YAML.parse(await read('.github/release.yml')) as {
      changelog: {
        exclude: { labels: string[] };
        categories: { title: string; labels: string[] }[];
      };
    };
    expect(generated.changelog.categories.map((c) => c.labels[0])).toEqual([
      'type:feat',
      'type:fix',
      'type:perf',
      'type:docs',
      'dependencies',
      '*',
    ]);
    expect(generated.changelog.exclude.labels).toContain('autorelease: tagged');
  });
});
