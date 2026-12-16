import { describe, expect, it } from 'bun:test';

import { REPO_ROOT } from './lib/git.ts';

describe('the bug form', () => {
  // GitHub drops a parameter that names no field, silently.
  it('has every field `ulsp report` fills in', async () => {
    const source = await Bun.file(`${REPO_ROOT}/engine/src/report/report.cpp`).text();
    const url = source.slice(source.indexOf('std::string issue_url('));
    const filled = [...url.matchAll(/field\("(\w+)"/g)].map((m) => m[1] as string);
    const form = Bun.YAML.parse(
      await Bun.file(`${REPO_ROOT}/.github/ISSUE_TEMPLATE/bug.yml`).text(),
    ) as { body: { id?: string }[] };
    const ids = form.body.flatMap((field) => field.id ?? []);
    expect(filled).toContain('crash');
    expect(filled.filter((name) => name !== 'title' && !ids.includes(name))).toEqual([]);
  });
});
