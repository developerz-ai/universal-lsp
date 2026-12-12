import { expect, it } from 'bun:test';
import { computeAffected, PORTABILITY_RUNNERS, portabilityRunners } from './lib/affected.ts';
import { REPO_ROOT } from './lib/git.ts';

interface Step {
  name?: string;
  run?: string;
  if?: string;
}

interface Job {
  steps: Step[];
  if?: string;
  needs?: string[];
}

const ci = await Bun.file(`${REPO_ROOT}/.github/workflows/ci.yml`).text();
const ciJobs = (Bun.YAML.parse(ci) as { jobs: Record<string, Job> }).jobs;

it('tests the daemon on the Windows runner in the portability matrix', () => {
  const test = ciJobs.portability?.steps.find((s) => s.run?.includes('--windows-dev'));
  expect(test?.if).toBe("matrix.runner == 'windows-2025'");
  expect(test?.run).toBe('bun run scripts/release/native-build.ts --windows-dev');
  const standalone = ciJobs.portability?.steps.find(
    (s) => s.name === 'Build graph-lite standalone',
  );
  expect(standalone?.if).toBe("contains(needs.detect.outputs.subsystems, 'graph-lite')");
  expect(ciJobs.ci?.needs).toContain('portability');
  expect(ciJobs.portability?.if).toBe("needs.detect.outputs.portability_runners != '[]'");
  expect(
    portabilityRunners(computeAffected(['engine/src/daemon/socket_win.cpp']).subsystems),
  ).toEqual(['windows-2025']);
  expect(portabilityRunners(computeAffected(['graph-lite/src/model.cpp']).subsystems)).toEqual([
    ...PORTABILITY_RUNNERS,
  ]);
  expect(portabilityRunners(computeAffected(['docs/engine/daemon.md']).subsystems)).toEqual([]);
});
