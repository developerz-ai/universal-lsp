/**
 * The files of a change that a macOS or Windows cell can see. Two files change in most pull
 * requests and say nothing to one: a CMakeLists.txt that lists another source or suite, and a
 * ci.yml whose `portability` job is what it was. By their names alone they brought both cells,
 * 17 to 20 minutes each, to 27 of the 30 last pull requests that built.
 *
 * READ FROM THE CONTENT, both sides of it; a side that cannot be read is a change.
 */
import { UNKNOWN_BASE } from './affected.ts';
import { buildRules } from './cmake-rules.ts';
import { run } from './cmd.ts';
import { filesAt, REPO_ROOT } from './git.ts';

type Tree = (path: string) => string | undefined;

const CI = '.github/workflows/ci.yml';

/** What the cells do, as ci.yml says it: the job, and what every job of the workflow gets. */
function portabilityJob(yaml: string): string {
  try {
    const { env, defaults, permissions, jobs } = Bun.YAML.parse(yaml) as {
      env?: unknown;
      defaults?: unknown;
      permissions?: unknown;
      jobs: Record<string, unknown>;
    };
    return JSON.stringify([env, defaults, permissions, jobs.portability]);
  } catch {
    return yaml; // Equal to nothing but itself.
  }
}

/** How to read what `path` says to a cell; undefined for a file any change of which it sees. */
const sayingOf = (path: string) =>
  path === CI ? portabilityJob : path.endsWith('CMakeLists.txt') ? buildRules : undefined;

export function seenOffLinux(changed: readonly string[], before: Tree, after: Tree): string[] {
  return changed.filter((path) => {
    const saying = sayingOf(path);
    if (saying === undefined) return true;
    const [was, is] = [before(path), after(path)];
    return was === undefined || is === undefined || saying(was) !== saying(is);
  });
}

/** The same of a change by its base: `changed` is what HEAD adds to its merge base with `baseRef`. */
export async function portableChange(
  baseRef: string,
  changed: readonly string[],
  root = REPO_ROOT,
): Promise<string[]> {
  if (changed.includes(UNKNOWN_BASE)) return [...changed];
  const fork = await run(['git', 'merge-base', baseRef, 'HEAD'], root);
  if (fork.code !== 0) return [...changed];
  const read = (ref: string) => filesAt(ref, changed.filter(sayingOf), root);
  return seenOffLinux(changed, await read(fork.stdout.trim()), await read('HEAD'));
}
