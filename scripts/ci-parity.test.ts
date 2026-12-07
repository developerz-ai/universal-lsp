import { describe, expect, it } from 'bun:test';

import { GATE_STEPS, stepCommand } from './lib/gate.ts';
import { REPO_ROOT } from './lib/git.ts';

/**
 * Drift between the local gate and CI is invisible until it costs a day, so
 * assert it. A check that exists only in CI makes agents push red repeatedly and
 * blame the flake; a check that exists only locally means CI is not a gate.
 */
const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();

describe('CI parity', () => {
  it('CI runs every command bin/check runs', () => {
    const missing = GATE_STEPS.filter((s) => !ci.includes(stepCommand(s))).map(stepCommand);
    expect(missing).toEqual([]);
  });

  it('CI pins runners deliberately', () => {
    // Changing where CI runs means changing this assertion in the same commit,
    // with a human deciding. A "temporary" runner switch nobody reverses is how
    // a repo's required check goes absent rather than red.
    const runners = [...ci.matchAll(/runs-on:\s*(\S+)/g)].map((m) => m[1]);
    expect(runners.length).toBeGreaterThan(0);
    expect([...new Set(runners)]).toEqual(['ubuntu-latest']);
  });

  it('every CI job carries a timeout — a hung job holds the merge and teaches nothing', () => {
    // Scan the jobs block only: `on:` also has two-space keys, and counting
    // those made this assertion pass or fail for the wrong reason.
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const timeouts = [...jobsBlock.matchAll(/^ {4}timeout-minutes:/gm)];

    expect(jobs.length).toBeGreaterThan(0);
    expect(timeouts.length).toBe(jobs.length);
  });

  it('the aggregate job needs every other job, so a new job cannot be forgotten', () => {
    const jobsBlock = ci.slice(ci.indexOf('\njobs:\n'));
    const jobs = [...jobsBlock.matchAll(/^ {2}([a-z][a-z0-9-]*):$/gm)].map((m) => m[1]);
    const aggregate = jobsBlock.match(/^ {4}needs: \[([^\]]+)\]/m)?.[1] ?? '';
    const needed = aggregate.split(',').map((s) => s.trim());

    // Every job except the aggregate itself must be in its needs list.
    expect(jobs.filter((j) => j !== 'ci' && !needed.includes(j))).toEqual([]);
  });
});

/**
 * The release and image workflows run rarely and unattended, with the widest
 * tokens in the repo. Their shape is asserted here because nobody is watching
 * when they run: a drifted permission or an unpinned action is found by an
 * attacker or by a failed release, never by a reviewer.
 */
interface Job {
  name?: string;
  'runs-on': string;
  'timeout-minutes'?: number;
  permissions?: Record<string, string>;
  concurrency?: { group: string; 'cancel-in-progress': boolean };
  strategy?: { matrix?: { include?: Array<Record<string, string>> } };
  steps: Array<{ uses?: string; run?: string }>;
}
interface Workflow {
  name: string;
  on: Record<string, { workflows?: string[] }>;
  permissions?: Record<string, string>;
  jobs: Record<string, Job>;
}

const WORKFLOWS = ['ci.yml', 'release.yml', 'images.yml'] as const;
type WorkflowFile = (typeof WORKFLOWS)[number];

const text = {} as Record<WorkflowFile, string>;
const parsed = {} as Record<WorkflowFile, Workflow>;
for (const file of WORKFLOWS) {
  text[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
  parsed[file] = Bun.YAML.parse(text[file]) as Workflow;
}
const jobsOf = (file: WorkflowFile) => Object.entries(parsed[file].jobs);

/** Runner labels a workflow can land on: literal `runs-on` plus every matrix `runner`. */
function runnerLabels(file: WorkflowFile): string[] {
  const labels = new Set<string>();
  for (const [, job] of jobsOf(file)) {
    if (!job['runs-on'].includes('matrix.runner')) labels.add(job['runs-on']);
    else for (const cell of job.strategy?.matrix?.include ?? []) labels.add(cell.runner as string);
  }
  return [...labels].sort();
}

/** Ids of the jobs granted `scope: write`. */
const jobsWith = (file: WorkflowFile, scope: string) =>
  jobsOf(file)
    .filter(([, job]) => job.permissions?.[scope] === 'write')
    .map(([id]) => id);

describe('release + image workflows', () => {
  it('every action in every workflow is pinned to a full commit SHA, with its version beside it', () => {
    // A tag is a pointer its owner can move; a SHA is the code that was reviewed.
    const unpinned: string[] = [];
    for (const file of WORKFLOWS) {
      for (const line of text[file].split('\n')) {
        if (!/^\s*(?:- )?uses:/.test(line)) continue;
        if (!/uses: [\w.-]+\/[\w./-]+@[0-9a-f]{40} # v\d/.test(line)) {
          unpinned.push(`${file}: ${line.trim()}`);
        }
      }
    }
    expect(unpinned).toEqual([]);
  });

  it('every release and image job carries a timeout', () => {
    for (const file of ['release.yml', 'images.yml'] as const) {
      const missing = jobsOf(file)
        .filter(([, job]) => typeof job['timeout-minutes'] !== 'number')
        .map(([id]) => `${file}:${id}`);
      expect(missing).toEqual([]);
    }
  });

  it('runs on exactly the runners decided here', () => {
    // macOS and Windows are the most expensive minutes there are: tag-only, in
    // release.yml, and nowhere else. A label nothing serves leaves a job queued
    // forever, so adding one is a decision made in this file.
    expect(runnerLabels('release.yml')).toEqual([
      'macos-15',
      'macos-15-intel',
      'ubuntu-24.04-arm',
      'ubuntu-latest',
      'windows-2025',
    ]);
    expect(runnerLabels('images.yml')).toEqual(['ubuntu-24.04-arm', 'ubuntu-latest']);
    expect(Object.keys(parsed['release.yml'].on)).toEqual(['push']);
  });

  it('grants nothing at workflow level and write scopes only to the jobs that use them', () => {
    for (const file of ['release.yml', 'images.yml'] as const) {
      expect(parsed[file].permissions).toEqual({ contents: 'read' });
    }
    expect(jobsWith('release.yml', 'contents')).toEqual(['publish']);
    expect(jobsWith('release.yml', 'id-token')).toEqual(['sign']);
    expect(jobsWith('release.yml', 'attestations')).toEqual(['sign']);
    expect(jobsWith('release.yml', 'packages')).toEqual([]);

    expect(jobsWith('images.yml', 'packages')).toEqual(['ci-image', 'build', 'publish', 'promote']);
    for (const scope of ['contents', 'id-token', 'attestations']) {
      expect(jobsWith('images.yml', scope)).toEqual([]);
    }
  });

  it('a job holding an OIDC token runs no code from the tree and restores no cache', () => {
    // A poisoned cache or a script from the checkout would run with the signing
    // identity. The signing job's only inputs are this run's own artifacts.
    const allowed = [
      'actions/download-artifact',
      'actions/upload-artifact',
      'actions/attest-build-provenance',
      'sigstore/cosign-installer',
    ];
    const offenders: string[] = [];
    for (const file of ['release.yml', 'images.yml'] as const) {
      for (const [id, job] of jobsOf(file)) {
        if (job.permissions?.['id-token'] !== 'write') continue;
        for (const step of job.steps) {
          const action = step.uses?.split('@')[0];
          if (action && !allowed.includes(action)) offenders.push(`${file}:${id} uses ${action}`);
          if (/\bbunx?\s|(?:^|\s)(?:bin|scripts|docker)\//m.test(step.run ?? '')) {
            offenders.push(`${file}:${id} runs a script from the tree`);
          }
        }
      }
    }
    expect(offenders).toEqual([]);
  });

  it('builds every target the packager knows, and refuses to sign fewer', async () => {
    const { TARGETS } = await import('./release/package.ts');
    const jobs = parsed['release.yml'].jobs;
    const built = [jobs.linux, jobs.native]
      .flatMap((job) => job?.strategy?.matrix?.include ?? [])
      .map((cell) => cell.target as string);
    expect(built.sort()).toEqual([...TARGETS].sort());
    const presence = jobs.sign?.steps.find((step) => step.run?.includes('for target in'))?.run;
    expect(presence).toContain(`for target in ${TARGETS.join(' ')};`);
  });

  it('promotes latest in its own serialized job, on the verdict of the real aggregate', () => {
    const promote = parsed['images.yml'].jobs.promote as Job;
    expect(promote.concurrency).toEqual({
      group: 'promote-ulsp-latest',
      'cancel-in-progress': false,
    });
    // The promotion reads ci.yml's aggregate job by NAME, and wakes on the CI
    // workflow by NAME. Renaming either silently stops `latest` from moving.
    const script = promote.steps.map((step) => step.run ?? '').join('\n');
    expect(script).toContain(`select(.name == "${parsed['ci.yml'].jobs.ci?.name}")`);
    expect(script).toContain('actions/workflows/ci.yml/runs');
    expect(parsed['images.yml'].on.workflow_run?.workflows).toEqual([parsed['ci.yml'].name]);
    // Smoke-tested before the channel moves.
    expect(script).toContain('docker/smoke.sh');
    expect(script.indexOf('docker/smoke.sh')).toBeLessThan(script.indexOf(':latest'));
  });

  it('every image is smoke-tested before it is pushed', () => {
    const steps = (parsed['images.yml'].jobs.build as Job).steps.map((step) => step.run ?? '');
    const smoke = steps.findIndex((run) => run.includes('docker/smoke.sh'));
    const push = steps.findIndex((run) => run.includes('docker push'));
    expect(smoke).toBeGreaterThan(-1);
    expect(push).toBeGreaterThan(smoke);
  });
});

describe('Dockerfiles', () => {
  it('pin every base image by digest', async () => {
    // A tag is rebuilt under you; the digest is the bytes that were tested.
    for (const file of ['docker/release.Dockerfile', 'docker/ci.Dockerfile']) {
      const lines = (await Bun.file(`${REPO_ROOT}/${file}`).text()).split('\n');
      const stages = new Set<string>(['scratch']);
      const from = lines.filter((line) => /^FROM\s/.test(line));
      expect(from.length).toBeGreaterThan(0);
      for (const line of from) {
        const [, image = '', , alias] = line.split(/\s+/);
        if (!stages.has(image)) expect(`${file}: ${image}`).toMatch(/@sha256:[0-9a-f]{64}$/);
        if (alias) stages.add(alias);
      }
    }
  });

  it('the toolchain image installs the bun version the repo pins', async () => {
    const pinned = (await Bun.file(`${REPO_ROOT}/.bun-version`).text()).trim();
    const dockerfile = await Bun.file(`${REPO_ROOT}/docker/ci.Dockerfile`).text();
    expect(dockerfile.match(/^ARG BUN_VERSION=(\S+)$/m)?.[1]).toBe(pinned);
  });

  it('the release image is scratch and starts the MCP server in runner mode', async () => {
    const lines = (await Bun.file(`${REPO_ROOT}/docker/release.Dockerfile`).text()).split('\n');
    expect(lines).toContain('ENTRYPOINT ["/ulsp", "serve", "--mcp", "--no-daemon"]');
    expect(lines.filter((line) => /^FROM\s/.test(line)).at(-1)).toBe('FROM scratch');
  });
});
