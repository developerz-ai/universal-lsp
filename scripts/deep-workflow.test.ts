import { describe, expect, it } from 'bun:test';

import { type DeepJob, deepJobs } from './lib/deep.ts';
import { REPO_ROOT } from './lib/git.ts';
import { DEEP_CHECK } from './release/ci-passed.ts';

/**
 * deep.yml is green or there is no release (release.yml's `verify`), so what it asks has to be all
 * of scripts/lib/deep.ts, and its last job may say yes to nothing else than that.
 */
interface Step {
  id?: string;
  name?: string;
  uses?: string;
  if?: string;
  run?: string;
  env?: Record<string, string>;
  with?: Record<string, unknown>;
}
interface Job {
  name: string;
  needs?: string | string[];
  if?: string;
  strategy?: { 'fail-fast': boolean; matrix: Record<string, string> };
  permissions?: Record<string, string>;
  outputs?: Record<string, string>;
  steps: Step[];
}
const text = await Bun.file(`${REPO_ROOT}/.github/workflows/deep.yml`).text();
const deep = Bun.YAML.parse(text) as {
  on: Record<string, unknown>;
  permissions: Record<string, string>;
  concurrency: { group: string; 'cancel-in-progress': boolean };
  jobs: Record<string, Job>;
};
const { plan, group, deep: last } = deep.jobs as Record<string, Job>;
const expression = (inside: string) => `$${`{{ ${inside} }}`}`;

describe('deep.yml', () => {
  it('takes its jobs from deep.ts, and names none', () => {
    expect(Object.keys(deep.jobs)).toEqual(['plan', 'group', 'deep']);
    expect(plan?.steps.at(-1)?.run).toBe('bun run scripts/release/deep-plan.ts --sha "$SHA"');
    expect(plan?.outputs).toEqual({
      jobs: expression('steps.plan.outputs.jobs'),
      proven: expression('steps.plan.outputs.proven'),
    });
    expect(group?.needs).toBe('plan');
    expect(group?.strategy).toEqual({
      'fail-fast': false,
      matrix: { include: expression('fromJSON(needs.plan.outputs.jobs)') },
    });
    const ran = group?.steps.find((step) => step.run?.startsWith('bin/check'));
    expect(ran).toMatchObject({
      run: 'bin/check --deep --group "$GROUP"',
      env: { GROUP: expression('matrix.group') },
    });
    expect(ran?.if).toBeUndefined();
  });

  it('reads of a job only what deep.ts says of it, and never says what one of them is not', () => {
    const fields = new Set([...text.matchAll(/\bmatrix\.(\w+)/g)].map(([, field]) => field));
    const said = Object.keys(deepJobs()[0] as DeepJob);
    expect([...fields].sort()).toEqual(said.sort());
    // A group that is renamed there would lose what is done for it here.
    const jobs = deepJobs().map((job) => job.group);
    const named = [...text.matchAll(/matrix\.group == '([^']+)'/g)].map(([, name]) => name);
    expect(named.filter((name) => !jobs.includes(name ?? ''))).toEqual([]);
  });

  it('is started by hand or at a tag, and no run of a commit stops another one', () => {
    expect(Object.keys(deep.on)).toEqual(['workflow_dispatch']);
    expect(deep.concurrency).toEqual({
      group: `deep-${expression('github.sha')}`,
      'cancel-in-progress': false,
    });
  });

  it('holds nothing worth taking: it reads, has no secret and saves no cache', () => {
    expect(deep.permissions).toEqual({ contents: 'read' });
    expect(plan?.permissions).toEqual({ contents: 'read', checks: 'read' });
    for (const job of [group, last]) expect(job?.permissions).toBeUndefined();
    expect(text).not.toContain('secrets.');
    expect(text).not.toMatch(/uses: actions\/cache(?:\/save)?@/);
    // The jobs run downloaded projects through ulsp and strangers' indexers: they get no token.
    expect(JSON.stringify(group)).not.toContain('github.token');
  });

  it('is green when every group is, or was on the same code, and in no other case', async () => {
    expect(last?.name).toBe(DEEP_CHECK);
    expect(last?.needs).toEqual(['plan', 'group']);
    // Not `!cancelled()`: a cancelled run would leave no verdict, and a release wait for one.
    expect(last?.if).toBe('always()');
    const [verdict, ...more] = last?.steps ?? [];
    expect(more).toEqual([]);
    expect(verdict?.env).toEqual({
      PLAN: expression('needs.plan.result'),
      PROVEN: expression('needs.plan.outputs.proven'),
      CHECKS: expression('needs.group.result'),
    });
    const results = ['success', 'failure', 'cancelled', 'skipped'];
    const green: string[] = [];
    for (const PLAN of results)
      for (const CHECKS of results)
        for (const PROVEN of ['', 'a'.repeat(40)]) {
          const env = { PATH: process.env.PATH, PLAN, CHECKS, PROVEN, GITHUB_RUN_ID: '7' };
          const shell = Bun.spawn(['bash', '-e', '-c', verdict?.run ?? 'exit 99'], {
            env,
            stdout: 'ignore',
            stderr: 'ignore',
          });
          if ((await shell.exited) === 0) green.push(`${PLAN} ${CHECKS} ${PROVEN && 'proven'}`);
        }
    expect(green).toEqual(['success success ', 'success skipped proven']);
  });
});
