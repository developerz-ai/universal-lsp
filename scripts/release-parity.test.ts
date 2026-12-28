import { describe, expect, it } from 'bun:test';
import { chmodSync, unlinkSync } from 'node:fs';

import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { scratchDir } from './lib/scratch.ts';

/** Pin the trust boundary of unattended release and image workflows. */
interface Job {
  name?: string;
  /** A whole workflow in this job's place: then it has no runner and no step of its own. */
  uses?: string;
  'runs-on': string;
  'timeout-minutes'?: number;
  permissions?: Record<string, string>;
  concurrency?: { group: string; 'cancel-in-progress': boolean };
  strategy?: { matrix?: { include?: Array<Record<string, string>> } };
  needs?: string | string[];
  if?: string;
  env?: Record<string, string>;
  steps: Step[];
}
interface Step {
  id?: string;
  name?: string;
  if?: string;
  uses?: string;
  run?: string;
  with?: Record<string, string>;
  env?: Record<string, string>;
}
interface Workflow {
  name: string;
  on: Record<string, { workflows?: string[] }>;
  permissions?: Record<string, string>;
  jobs: Record<string, Job>;
}

const WORKFLOWS = ['ci.yml', 'release.yml', 'release-build.yml', 'images.yml'] as const;
type WorkflowFile = (typeof WORKFLOWS)[number];

const text = {} as Record<WorkflowFile, string>;
const parsed = {} as Record<WorkflowFile, Workflow>;
for (const file of WORKFLOWS) {
  text[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
  parsed[file] = Bun.YAML.parse(text[file]) as Workflow;
  for (const job of Object.values(parsed[file].jobs)) job.steps ??= [];
}
/** What runs with a release's rights or makes its files. */
const RELEASE = ['release.yml', 'release-build.yml', 'images.yml'] as const;
const jobsOf = (file: WorkflowFile) => Object.entries(parsed[file].jobs);

const everyWorkflow: Record<string, string> = {};
for (const file of new Bun.Glob('*.yml').scanSync(`${REPO_ROOT}/.github/workflows`)) {
  everyWorkflow[file] = await Bun.file(`${REPO_ROOT}/.github/workflows/${file}`).text();
}

/** Runner labels a workflow can land on: literal `runs-on` plus every matrix `runner`. */
function runnerLabels(file: WorkflowFile): string[] {
  const labels = new Set<string>();
  for (const [, job] of jobsOf(file)) {
    if (job.uses) continue;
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
    const unpinned: string[] = [];
    for (const [file, body] of Object.entries(everyWorkflow)) {
      for (const line of body.split('\n')) {
        // A workflow of this repository is the same commit's: there is nothing to pin.
        if (!/^\s*(?:- )?uses: (?!\.\/\.github\/)/.test(line)) continue;
        if (!/uses: [\w.-]+\/[\w./-]+@[0-9a-f]{40} # v\d/.test(line)) {
          unpinned.push(`${file}: ${line.trim()}`);
        }
      }
    }
    expect(unpinned).toEqual([]);
  });

  it('no workflow is triggered by pull_request_target', async () => {
    // `on` may be one event, a list or a mapping.
    const events = (on: unknown) =>
      typeof on === 'string' ? [on] : Array.isArray(on) ? on : Object.keys(on ?? {});
    for (const on of ['x', ['x'], { x: null }]) expect(events(on)).toEqual(['x']);

    const triggered: string[] = [];
    const files = new Bun.Glob('.github/workflows/*.{yml,yaml}');
    for await (const file of files.scan({ cwd: REPO_ROOT, dot: true })) {
      const { on } = Bun.YAML.parse(await Bun.file(`${REPO_ROOT}/${file}`).text()) as Workflow;
      if (events(on).includes('pull_request_target')) triggered.push(file);
    }
    expect(triggered).toEqual([]);
  });

  it('every release and image job carries a timeout', () => {
    for (const file of RELEASE) {
      const missing = jobsOf(file)
        .filter(([, job]) => !job.uses && typeof job['timeout-minutes'] !== 'number')
        .map(([id]) => `${file}:${id}`);
      expect(missing).toEqual([]);
    }
  });

  it('runs on exactly the runners decided here', () => {
    expect(runnerLabels('release.yml')).toEqual(['macos-15', 'ubuntu-latest']);
    expect(runnerLabels('release-build.yml')).toEqual([
      'macos-15',
      'macos-15-intel',
      'ubuntu-24.04-arm',
      'ubuntu-latest',
      'windows-2025',
    ]);
    expect(runnerLabels('images.yml')).toEqual(['ubuntu-latest']);
    expect(Object.keys(parsed['release.yml'].on)).toEqual(['workflow_dispatch']);
  });

  it('grants nothing at workflow level and write scopes only to the jobs that use them', () => {
    for (const file of RELEASE) {
      expect(parsed[file].permissions).toEqual({ contents: 'read' });
    }
    expect(jobsOf('release-build.yml').filter(([, job]) => job.permissions)).toEqual([]);
    expect(jobsWith('release.yml', 'contents')).toEqual(['publish']);
    expect(jobsWith('release.yml', 'id-token')).toEqual(['sign', 'npm']);
    expect(jobsWith('release.yml', 'attestations')).toEqual(['sign']);
    expect(jobsWith('release.yml', 'packages')).toEqual(['image']);

    expect(jobsWith('images.yml', 'packages')).toEqual(['ci-image']);
    for (const scope of ['contents', 'id-token', 'attestations']) {
      expect(jobsWith('images.yml', scope)).toEqual([]);
    }
  });

  it('a job holding an OIDC token runs no code from the tree and restores no cache', () => {
    const allowed = [
      'actions/download-artifact',
      'actions/upload-artifact',
      'actions/attest-build-provenance',
      'sigstore/cosign-installer',
      // npm's trusted publishing needs Node >= 22.14; the step restores no cache.
      'actions/setup-node',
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

  const release = parsed['release.yml'].jobs;
  const engine = "startsWith(github.ref_name, 'v')";
  const library = "startsWith(github.ref_name, 'graph-lite-v')";
  const needsOf = (job: Job | undefined) => [job?.needs ?? []].flat();
  const condition = (job: Job | undefined) => job?.if?.replace(/\s+/g, ' ');

  it('starts unsigned builds, full macOS tests and the Rust wait in parallel after verification', () => {
    const { verify, build, macos, 'graph-lite': graphLite } = release;
    expect(verify?.steps.at(-2)?.run).toBe(
      'bun run scripts/release/version-check.ts --tag "$REF_NAME"',
    );
    expect(verify?.steps.at(-1)?.run).toBe(
      'bun run scripts/release/ci-passed.ts --sha "$SHA" --timeout-min 60',
    );
    expect(verify?.steps.filter((step) => step.if)).toEqual([]);
    expect(build?.uses).toBe('./.github/workflows/release-build.yml');
    expect(macos?.['runs-on']).toBe('macos-15');
    expect(macos?.steps.at(-1)?.run).toContain(
      'bun run scripts/release/native-build.ts --macos-dev',
    );
    expect(macos?.steps.filter((step) => step.if)).toEqual([]);
    for (const [job, tag] of [
      [build, engine],
      [macos, engine],
      [release['wait-rust'], engine],
      [graphLite, library],
    ] as const) {
      expect(needsOf(job)).toEqual(['verify']);
      // No status function: GitHub implicitly requires successful needs.
      expect(job?.if).toBe(tag);
    }
  });

  it('waits for the isolated Rust verdict on the exact engine tag and commit', async () => {
    const { RUST_TRUTH_CHECK } = await import('./release/ci-passed.ts');
    const { jobs } = Bun.YAML.parse(everyWorkflow['rust-truth.yml'] ?? '') as Workflow;
    expect(Object.values(jobs).map((job) => job.name)).toEqual([
      `\${{ github.ref_type == 'tag' && format('${RUST_TRUTH_CHECK} at {0}', github.ref_name) || '${RUST_TRUTH_CHECK} rehearsal' }}`,
    ]);
    const gate = release['wait-rust'];
    expect(gate?.permissions).toEqual({ contents: 'read', checks: 'read' });
    const wait = gate?.steps.at(-1);
    expect(wait?.env?.SHA).toBe('${{ github.sha }}');
    expect(wait?.env?.REF_NAME).toBe('${{ github.ref_name }}');
    expect(wait?.run).toBe(
      `bun run scripts/release/ci-passed.ts --sha "$SHA" --check "${RUST_TRUTH_CHECK} at $REF_NAME" --timeout-min 45`,
    );
    expect(gate?.steps.every((step) => !step.if)).toBe(true);
    expect(text['release.yml']).not.toContain('scip-ripgrep');
    using scratch = scratchDir('ulsp-rust-verdict-');
    const sha = 'a'.repeat(40);
    const checkName = `${RUST_TRUTH_CHECK} at v1.5.0`;
    const endpoint = (commit: string, name: string) =>
      `repos/example/ulsp/commits/${commit}/check-runs?check_name=${encodeURIComponent(name)}`;
    await Bun.write(
      `${scratch.dir}/gh`,
      '#!/bin/sh\nif [ "$2" = "$CHECK" ]; then printf "%s\\n" "$RUNS"; else echo "[]"; fi\n',
    );
    chmodSync(`${scratch.dir}/gh`, 0o755);
    for (const [check, result, code] of [
      [endpoint(sha, checkName), 'success', 0],
      [endpoint(sha, checkName), 'failure', 1],
      [endpoint(sha, checkName), 'cancelled', 1],
      [endpoint(sha, `${RUST_TRUTH_CHECK} at v1.4.0`), 'success', 1],
      [endpoint(sha, `${RUST_TRUTH_CHECK} rehearsal`), 'success', 1],
      [endpoint('b'.repeat(40), checkName), 'success', 1],
    ] as const) {
      const args = [process.execPath, 'scripts/release/ci-passed.ts', '--sha', sha];
      const query = ['--check', checkName, '--timeout-min', '0.000001'];
      const ran = await run([...args, ...query], REPO_ROOT, {
        PATH: `${scratch.dir}:${process.env.PATH}`,
        GITHUB_REPOSITORY: 'example/ulsp',
        CHECK: check,
        RUNS: JSON.stringify([{ status: 'completed', conclusion: result }]),
      });
      expect({ check, result, code: ran.code }).toEqual({ check, result, code });
    }
  });

  const uploads = (job: Job) =>
    job.steps.some(
      (step) =>
        step.uses?.startsWith('actions/upload-artifact@') && step.with?.name?.startsWith('dist-'),
    );
  it('builds every target the packager knows, and refuses to sign fewer', async () => {
    const producers = Object.entries(release)
      .filter(([id, job]) => id !== 'sign' && (uploads(job) || job.uses))
      .map(([id]) => id);
    expect(producers).toEqual(['build', 'graph-lite']);
    const { TARGETS } = await import('./release/package.ts');
    const { linux, native } = parsed['release-build.yml'].jobs;
    const built = [linux, native].flatMap((job) => job?.strategy?.matrix?.include ?? []);
    expect(built.map((cell) => cell.target).sort()).toEqual([...TARGETS].sort());
    const steps = release.sign?.steps ?? [];
    const at = steps.findIndex((step) => step.name === 'Every target is present');
    const presence = steps[at];
    if (!presence?.run) throw new Error('sign has no asset preflight');
    expect(presence.if).toBe(engine);
    expect(at).toBeLessThan(steps.findIndex((step) => step.name === 'SHA256SUMS'));
    const assets = [
      ...TARGETS.flatMap((target) => [`ulsp-${target}.tar.gz`, `ulsp-${target}-debug.tar.gz`]),
      'ulsp.cdx.json',
      'ulsp-windows-x64.zip',
      'install.sh',
      'install.ps1',
      'ulsp_1.5.0_amd64.deb',
      'ulsp_1.5.0_arm64.deb',
      'ulsp-1.5.0-1.x86_64.rpm',
      'ulsp-1.5.0-1.aarch64.rpm',
    ];
    using scratch = scratchDir('ulsp-sign-assets-');
    const command = presence.run;
    const check = () => run(['bash', '-c', command], scratch.dir, { REF_NAME: 'v1.5.0' });
    for (const asset of assets) await Bun.write(`${scratch.dir}/${asset}`, 'present');
    expect((await check()).code).toBe(0);
    for (const asset of assets) {
      unlinkSync(`${scratch.dir}/${asset}`);
      const { code, stdout } = await check();
      expect(code).toBe(1);
      expect(stdout).toContain(`${asset} is missing`);
      await Bun.write(`${scratch.dir}/${asset}`, 'present');
    }
  });

  it('signs only after all required jobs succeed and only the other product jobs skip', () => {
    expect(needsOf(release.sign)).toEqual(['verify', 'wait-rust', 'build', 'macos', 'graph-lite']);
    expect(condition(release.sign)).toBe(
      `\${{ !cancelled() && github.ref_type == 'tag' && needs.verify.result == 'success' && ` +
        `(( ${engine} && needs.wait-rust.result == 'success' && ` +
        "needs.build.result == 'success' && needs.macos.result == 'success' && " +
        `needs.graph-lite.result == 'skipped' ) || ( ${library} && ` +
        "needs.graph-lite.result == 'success' && needs.wait-rust.result == 'skipped' && " +
        "needs.build.result == 'skipped' && needs.macos.result == 'skipped' )) }}",
    );
    for (const file of ['release.yml', 'images.yml'] as const)
      expect(text[file]).not.toMatch(/if:.*failure\(\)/);
  });

  it('sign signs SHA256SUMS with minisign, checks it against the shipped key, and uploads it', async () => {
    const pub = (await Bun.file(`${REPO_ROOT}/packaging/minisign.pub`).text()).split('\n')[1];
    const steps = release.sign?.steps ?? [];
    const at = steps.findIndex((step) => step.run?.includes('minisign -S'));
    const signing = steps[at];
    expect(signing?.env?.ULSP_MINISIGN_KEY).toBe(`\${{ secrets.ULSP_MINISIGN_KEY }}`);
    expect(signing?.env?.MINISIGN_PUBKEY).toBe(pub as string);
    expect(signing?.run).toContain('::error::the ULSP_MINISIGN_KEY secret is not set');
    expect(signing?.run).toContain(
      'minisign -V -P "$MINISIGN_PUBKEY" -m SHA256SUMS -x SHA256SUMS.minisig',
    );
    expect(at).toBeGreaterThan(steps.findIndex((step) => step.name === 'SHA256SUMS'));
    const upload = steps.find((step) => step.with?.name === 'dist-signed');
    expect(upload?.with?.path).toContain('dist/SHA256SUMS.minisig');
  });

  it('each secret reaches only the job that uses it', () => {
    const holders: Record<string, string[]> = {};
    for (const [id, job] of Object.entries(release)) {
      for (const [, name] of JSON.stringify(job).matchAll(/secrets\.(\w+)/g)) {
        holders[name as string] = [...new Set([...(holders[name as string] ?? []), id])];
      }
    }
    expect(holders).toEqual({
      ULSP_MINISIGN_KEY: ['sign'],
      HOMEBREW_TAP_TOKEN: ['homebrew'],
    });
  });

  it('optional channels skip with a notice when their token is absent, and run after the release', () => {
    for (const [id, secret] of [['homebrew', 'HOMEBREW_TAP_TOKEN']] as const) {
      const job = release[id] as Job;
      expect(needsOf(job)).toContain('publish');
      const [check, ...rest] = job.steps;
      expect(check?.id).toBe('token');
      expect(check?.run).toContain(`::notice::${secret} is not set`);
      expect(check?.run).toContain('present=false');
      expect(rest.length).toBeGreaterThan(0);
      for (const step of rest) expect(step.if).toBe("steps.token.outputs.present == 'true'");
    }
  });

  it('npm publishes by trusted publishing: OIDC in the npm-publish environment, no token', () => {
    const npm = release.npm as Job & {
      environment?: { name: string };
    };
    expect(npm.environment?.name).toBe('npm-publish');
    expect(npm.permissions).toEqual({ contents: 'read', 'id-token': 'write' });
    const node = npm.steps.find((step) => step.uses?.startsWith('actions/setup-node@'));
    // registry-url writes an .npmrc whose empty token npm prefers over OIDC.
    expect(node?.with).toEqual({ 'node-version': '22.14.0', 'package-manager-cache': false });
    const run = npm.steps.map((step) => step.run ?? '').join('\n');
    // 11.6.x lost sigstore on a global install; 11.5.2 is the pin until a fix ships.
    expect(run).toContain('npm install -g npm@11.5.2');
    expect(run).not.toContain('.npmrc');
    expect(run).not.toContain('NPM_TOKEN');
  });

  it('npm fails, never skips, until the one-time bootstrap is done', () => {
    const steps = (release.npm as Job).steps;
    const bootstrap = steps.findIndex((step) => step.run?.includes('npm view "$name" name'));
    const publish = steps.findIndex((step) => step.run?.includes('npm publish'));
    expect(bootstrap).toBeGreaterThan(-1);
    expect(bootstrap).toBeLessThan(publish);
    expect(steps[bootstrap]?.run).toContain('releasing.md § npm bootstrap');
    // An existing package without its Trusted Publisher fails at publish, not at
    // the bootstrap check: that error must name the fix too (v0.2.1 died ENEEDAUTH).
    expect(steps[publish]?.run).toContain('ENEEDAUTH');
    expect(steps[publish]?.run).toContain('npm bootstrap step 3');
    expect(steps[bootstrap]?.run).toContain('exit 1');
    for (const step of steps) expect(step.if).toBeUndefined();
  });

  it('npm publishes what npm-packages built, one command each', () => {
    const run = release.npm?.steps.map((step) => step.run ?? '').join('\n') ?? '';
    expect(run).toContain('npm publish "./$tgz" --access public --ignore-scripts');
    expect(needsOf(release.npm)).toEqual(['publish', 'npm-packages']);
    expect(condition(release.npm)).toBe(
      `\${{ !cancelled() && needs.publish.result == 'success' && needs.npm-packages.result == 'success' }}`,
    );
  });

  it('a dispatch from anything but a release tag is refused before checkout', () => {
    const [guard, checkout] = (release.verify as Job).steps;
    expect(checkout?.uses).toStartWith('actions/checkout@');
    expect(guard?.run).toContain('refs/tags/v[0-9]* | refs/tags/graph-lite-v[0-9]*) ;;');
    expect(guard?.run).toContain(`"refs/tags/\${TAG}" != "$REF"`);
    expect(guard?.env).toEqual({
      REF: '$' + '{{ github.ref }}',
      TAG: '$' + '{{ inputs.tag }}',
    });
  });

  it('publish attaches the rendered manifests, and an engine release needs them', () => {
    expect(needsOf(release.publish)).toEqual(['sign', 'manifests', 'notes']);
    expect(condition(release.publish)).toBe(
      `\${{ !cancelled() && needs.sign.result == 'success' && needs.notes.result == 'success' && ` +
        `(( ${engine} && needs.manifests.result == 'success' ) || ` +
        `( ${library} && needs.manifests.result == 'skipped' )) }}`,
    );
    const run = release.publish?.steps.map((step) => step.run ?? '').join('\n') ?? '';
    expect(run).toContain('assets+=(manifests/*/*)');
    expect(needsOf(release.manifests)).toEqual(['sign']);
    expect(needsOf(release.homebrew)).toContain('manifests');
  });

  const imageSteps = (release.image as Job).steps;
  const placing = imageSteps.at(-1)?.run ?? '';

  it('makes the image of the signed tarballs, and only once the release is published', () => {
    expect(needsOf(release.image)).toEqual(['publish']);
    expect(release.image?.if).toContain("needs.publish.result == 'success'");
    expect(release.image?.if).toContain("!contains(github.ref_name, '-')");
    expect(release.image?.concurrency).toEqual({
      group: 'publish-ulsp-image',
      'cancel-in-progress': false,
    });
    const at = (part: string) => imageSteps.findIndex((step) => step.run?.includes(part));
    expect(at('sha256sum --check --strict --ignore-missing SHA256SUMS')).toBeGreaterThan(-1);
    expect(at('scripts/release/image.ts')).toBe(imageSteps.length - 1);
    // Nobody else pushes it, or compiles for it.
    for (const file of ['release.yml', 'images.yml', 'release-please.yml'])
      expect(everyWorkflow[file]).not.toContain('release.Dockerfile');
    for (const [file, body] of Object.entries(everyWorkflow))
      expect({ file, promotes: /imagetools create|docker push/.test(body) }).toEqual({
        file,
        promotes: false,
      });
  });

  /** Replay image placement with a draft and a pulled release newer than all stable releases. */
  async function placed(tag: string, published: string[], pulled = 'v8.0.0'): Promise<string> {
    using scratch = scratchDir('ulsp-place-image-');
    await Bun.write(`${scratch.dir}/published`, published.map((t) => `${t}\n`).join(''));
    await Bun.write(
      `${scratch.dir}/gh`,
      `#!/bin/sh
case "$1 $2" in
  'release list')
    cat "${scratch.dir}/published"
    case "$*" in *--exclude-drafts*) ;; *) echo v9.0.0 ;; esac
    case "$*" in *--exclude-pre-releases*) ;; *) echo "${pulled}" ;; esac ;;
  'release view') [ "$3" = "${pulled}" ] && echo true || echo false ;;
  *) echo "unexpected: gh $*" >&2; exit 1 ;;
esac
`,
    );
    await Bun.write(`${scratch.dir}/bun`, '#!/bin/sh\necho "$*"\n');
    for (const name of ['gh', 'bun']) chmodSync(`${scratch.dir}/${name}`, 0o755);
    const { code, stdout, stderr } = await run(['bash', '-c', placing], REPO_ROOT, {
      ...process.env,
      PATH: `${scratch.dir}:${process.env.PATH}`,
      REF_NAME: tag,
      REPO: 'Some-Owner/universal-lsp',
    });
    expect({ code, stderr }).toEqual({ code: 0, stderr: '' });
    return stdout.trim();
  }

  it('moves latest to the newest release and never to the one that is run again', async () => {
    const command =
      'run scripts/release/image.ts --dist dist --image ghcr.io/some-owner/ulsp --version';
    const releases = ['graph-lite-v3.0.0', 'v1.10.0', 'v1.9.0', 'v2.0.0-beta.1'];
    expect(await placed('v1.10.0', releases)).toBe(`${command} 1.10.0 --latest`);
    expect(await placed('v1.9.0', releases)).toBe(`${command} 1.9.0`);
    // GitHub's list may be behind the release that was published a moment ago.
    expect(await placed('v1.11.0', releases)).toBe(`${command} 1.11.0 --latest`);
    // Pulled because it was bad, and its job is run again: the list does not have it on purpose.
    expect(await placed('v1.11.0', releases, 'v1.11.0')).toBe(`${command} 1.11.0`);
  });

  it('no job waits: a runner waiting is a runner the org lacks', () => {
    // Only release.yml does: `verify` for CI, `wait-rust` for the isolated tag verdict, and `npm`
    // for the registry to serve what it took (#429), 20 minutes at most.
    const polls = /\bsleep\b|--timeout-min|\buntil\b|\bwhile\b/;
    const waiting = (['images.yml', 'release.yml'] as const).flatMap((file) =>
      Object.entries(parsed[file].jobs)
        .filter(([, job]) => job.steps.some((step) => polls.test(step.run ?? '')))
        .map(([id]) => `${file}:${id}`),
    );
    expect(waiting).toEqual(['release.yml:verify', 'release.yml:wait-rust', 'release.yml:npm']);
  });

  it('builds the toolchain image when its file changes, on main', () => {
    const { on, jobs } = parsed['images.yml'];
    expect(on).toEqual({
      push: { branches: ['main'], paths: ['docker/ci.Dockerfile'] },
      workflow_dispatch: null,
    } as unknown as Workflow['on']);
    expect(Object.values(jobs).map((job) => job.if)).toEqual(["github.ref == 'refs/heads/main'"]);
  });
});
