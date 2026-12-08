import { describe, expect, it } from 'bun:test';
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { join } from 'node:path';

import { REPO_ROOT } from '../lib/git.ts';
import { checkTriage, TRIAGE_DIR } from './triage.ts';

const record = {
  kind: 'callers',
  symbol: 'Session (engine/session.cpp:12)',
  items: ['cli/main.cpp#run'],
  side: 'theirs-only',
  verdict: 'theirs_wrong',
  reason: 'codegraph matched a same-named function in another namespace',
};
const file = (records: unknown[]) => ({
  repo: 'universal-lsp',
  commit: '664c2a84',
  codegraph: '0.9.0',
  symbols: 8,
  records,
});
const exists = (p: string) => p === 'tests/engine/mcp/mcp_tools_test.cpp';

describe('differential triage records', () => {
  it('accepts a complete record', () => {
    expect(checkTriage(file([record]), exists)).toEqual([]);
  });

  it('flags a verdict outside the three, a missing reason, and a bad side', () => {
    const bad = checkTriage(
      file([{ ...record, verdict: 'unsure', reason: ' ', side: 'both' }]),
      exists,
    );
    expect(bad.join('\n')).toContain('verdict');
    expect(bad.join('\n')).toContain('reason');
    expect(bad.join('\n')).toContain('side');
  });

  it('demands a fix for "ours wrong": an existing test or an issue link', () => {
    const ours = { ...record, verdict: 'ours_wrong' };
    expect(checkTriage(file([ours]), exists).join('\n')).toContain('fix');
    expect(checkTriage(file([{ ...ours, fix: 'tests/nope_test.cpp' }]), exists)).toHaveLength(1);
    expect(
      checkTriage(file([{ ...ours, fix: 'tests/engine/mcp/mcp_tools_test.cpp' }]), exists),
    ).toEqual([]);
    expect(
      checkTriage(
        file([{ ...ours, fix: 'https://github.com/developerz-ai/universal-lsp/issues/7' }]),
        exists,
      ),
    ).toEqual([]);
  });

  it('flags a record that names no items', () => {
    expect(checkTriage(file([{ ...record, items: [] }]), exists).join('\n')).toContain('items');
  });

  it('flags a header without its provenance and an empty triage', () => {
    expect(checkTriage({ records: [record] }, exists).join('\n')).toContain('commit');
    expect(checkTriage(file([]), exists).join('\n')).toContain('no records');
  });

  it('every checked-in triage file is complete', () => {
    const dir = join(REPO_ROOT, TRIAGE_DIR);
    const files = readdirSync(dir).filter((f) => f.endsWith('.json'));
    expect(files.length).toBeGreaterThan(0);
    for (const f of files) {
      const problems = checkTriage(JSON.parse(readFileSync(join(dir, f), 'utf8')), (p) =>
        existsSync(join(REPO_ROOT, p)),
      );
      expect({ file: f, problems }).toEqual({ file: f, problems: [] });
    }
  });
});
