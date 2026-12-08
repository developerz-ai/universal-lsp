/**
 * The tag patterns release.yml releases from, read from the one place that
 * decides them: the ref guard that is `verify`'s first step
 * (`refs/tags/v[0-9]* | refs/tags/graph-lite-v[0-9]*`). Returned as GitHub
 * filter patterns: `v*`, `graph-lite-v*`.
 */
import { REPO_ROOT } from '../lib/git.ts';

export class ReleaseTagsError extends Error {}

interface Workflow {
  jobs: Record<string, { steps: Array<{ run?: string }> }>;
}

export async function releaseTagPatterns(root: string = REPO_ROOT): Promise<string[]> {
  const release = Bun.YAML.parse(
    await Bun.file(`${root}/.github/workflows/release.yml`).text(),
  ) as Workflow;
  const guard = release.jobs.verify?.steps[0]?.run ?? '';
  const patterns = [...guard.matchAll(/refs\/tags\/([\w-]+)\[0-9\]\*/g)].map((m) => `${m[1]}*`);
  if (patterns.length === 0) {
    throw new ReleaseTagsError(
      `release.yml: verify's first step names no refs/tags/<prefix>[0-9]* pattern; the ref guard moved or changed shape`,
    );
  }
  return patterns.sort();
}
