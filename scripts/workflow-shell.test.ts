import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

/**
 * What a step's shell hides. GitHub runs a script without a `shell:` as `bash -e`, and with
 * `shell: bash` as `bash -eo pipefail`: in the first a pipe is as good as its last command. The
 * trend of perf.yml read "no earlier release" out of every failed call of the API that way.
 */
interface Step {
  name?: string;
  run?: string;
  shell?: string;
}
interface Defaults {
  defaults?: { run?: { shell?: string } };
}

/** `script` without what a `|` means nothing else in: comments, quotes, `||`, and what `$(..)` runs. */
function bare(script: string): string {
  let text = script
    .replace(/'[^']*'/g, "''")
    .replace(/(^|\s)#.*$/gm, '$1')
    .replaceAll('||', ' or ');
  // Its status is that of the command around it, whatever pipefail says.
  for (let before = ''; before !== text; ) {
    before = text;
    text = text.replace(/\$\([^()]*\)/g, 'said');
  }
  return text.replace(/"(?:[^"\\]|\\.)*"/g, '""');
}

const hidesAPipe = ({ run = '', shell }: Step) =>
  shell === undefined && !/^\s*set -[a-z]*o pipefail\b/m.test(run) && bare(run).includes('|');

describe('the shell of a step', () => {
  it('is told of a pipe that fails in the middle', () => {
    for (const run of ['gh api x | jq .', 'a |\n  while read -r x; do echo "$x"; done'])
      expect(hidesAPipe({ run })).toBe(true);
    for (const step of [
      { run: 'set -euo pipefail\ngh api x | jq .' },
      { run: 'gh api x | jq .', shell: 'bash' },
      { run: "jq '.a | .b' x || exit 1 # a | b" },
      { run: 'echo "n=$(ccache --print-stats | awk \'{ print $2 }\')"' },
    ])
      expect({ step, hides: hidesAPipe(step) }).toEqual({ step, hides: false });
  });

  it('is told so in every workflow and action here', async () => {
    const hiding: string[] = [];
    let read = 0;
    for (const file of new Bun.Glob('.github/{workflows,actions}/**/*.yml').scanSync({
      cwd: REPO_ROOT,
      dot: true,
    })) {
      const all = Bun.YAML.parse(await Bun.file(`${REPO_ROOT}/${file}`).text()) as Defaults & {
        jobs?: Record<string, Defaults & { steps?: Step[] }>;
        runs?: { steps?: Step[] };
      };
      for (const job of [...Object.values(all.jobs ?? {}), all.runs ?? {}] as Array<
        Defaults & { steps?: Step[] }
      >)
        for (const step of job.steps ?? []) {
          read++;
          const shell = step.shell ?? job.defaults?.run?.shell ?? all.defaults?.run?.shell;
          if (hidesAPipe({ ...step, shell })) hiding.push(`${file}: ${step.name ?? step.run}`);
        }
    }
    expect(read).toBeGreaterThan(200);
    expect(hiding).toEqual([]);
  });
});
