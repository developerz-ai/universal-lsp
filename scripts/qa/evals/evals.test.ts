import { describe, expect, it } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join } from 'node:path';

import type { CorpusRepo } from '../corpus-manifest.ts';
import { latestEvals } from './judge.ts';
import { loadSuites, snapshotGrading } from './run.ts';
import { armSetup } from './session.ts';
import {
  exactFailures,
  gradingInputs,
  parseTranscript,
  type Suite,
  validateSuite,
} from './suite.ts';

const corpus: CorpusRepo[] = [
  {
    name: 'rg',
    url: 'https://github.com/o/rg',
    tag: 't',
    commit: 'abcdef1234567890'.padEnd(40, '0'),
    sha256: '',
    languages: ['rust'],
  },
  { name: 'me', self: true, languages: ['cpp'] },
];
const suite = (o: Partial<Suite> = {}): Suite => ({
  name: 'nav',
  repo: 'rg@abcdef123456',
  cases: [{ id: 'q1', question: 'Where?', rubric: 'rubrics/x.md', exact: [{ contains: 'a' }] }],
  ...o,
});
const exists = () => true;

describe('suite validation', () => {
  it('accepts a pinned suite and a self suite', () => {
    expect(validateSuite(suite(), corpus, exists)).toEqual([]);
    expect(validateSuite(suite({ repo: 'me@self' }), corpus, exists)).toEqual([]);
  });
  it('rejects a pin that drifted from the corpus, unknown repos and missing rubrics', () => {
    expect(validateSuite(suite({ repo: 'rg@000000000000' }), corpus, exists)[0]).toContain(
      'does not match',
    );
    expect(validateSuite(suite({ repo: 'nope@x' }), corpus, exists)[0]).toContain('not in');
    expect(validateSuite(suite(), corpus, () => false)[0]).toContain('rubric');
  });
  it('rejects empty and malformed cases', () => {
    const bad = suite({
      cases: [
        { id: 'Q 1', question: ' ', rubric: 'r', exact: [] },
        { id: 'q2', question: 'x', rubric: 'r', exact: [{ matches: '(' }] },
      ],
    });
    const errs = validateSuite(bad, corpus, exists).join('\n');
    expect(errs).toContain('id must match');
    expect(errs).toContain('empty question');
    expect(errs).toContain('at least one exact');
    expect(errs).toContain('bad regex');
  });
});

describe('exact checks', () => {
  it('reports each unmet check', () => {
    expect(
      exactFailures('see crates/regex/src/matcher.rs', [
        { matches: 'regex/src' },
        { contains: 'zzz' },
        { notContains: 'see' },
      ]),
    ).toEqual(['missing "zzz"', 'contains "see"']);
  });
});

it('records the rubric in effect before any eval arm starts', async () => {
  const first = suite().cases[0] as Suite['cases'][number];
  const second = { ...first, id: 'q2', question: 'Another question' };
  const selected = suite({ cases: [first, second] });
  let rubric = 'rubric when the evaluation started';
  let reads = 0;
  const inputs = await snapshotGrading([selected], 2, async () => {
    reads++;
    return rubric;
  });
  rubric = 'rubric amended while an arm was answering';
  expect(reads).toBe(1);
  expect(inputs.get(first)).not.toEqual(gradingInputs(first, rubric));
  expect(inputs.get(second)).toEqual(gradingInputs(second, 'rubric when the evaluation started'));
});

describe('transcript parsing', () => {
  const lines = [
    '{"type":"system","subtype":"init"}',
    '{"type":"assistant","message":{"content":[{"type":"tool_use","name":"mcp__ulsp__explore"},{"type":"text","text":"."}]}}',
    '{"type":"assistant","message":{"content":[{"type":"tool_use","name":"Read"}]}}',
    '{"type":"assistant","message":{"content":[{"type":"tool_use","name":"mcp__ulsp__symbol"}]}}',
    'not json',
    '{"type":"result","subtype":"success","is_error":false,"result":"answer","num_turns":4,"total_cost_usd":0.01,"usage":{"input_tokens":10,"cache_creation_input_tokens":5,"cache_read_input_tokens":100,"output_tokens":7}}',
  ].join('\n');
  it('counts tool calls, adoption, tokens and the answer', () => {
    const r = parseTranscript(lines, 1234, 'mcp__ulsp__');
    expect(r.answer).toBe('answer');
    expect(r.isError).toBe(false);
    expect(r.toolCalls).toEqual({ mcp__ulsp__explore: 1, Read: 1, mcp__ulsp__symbol: 1 });
    expect(r.mcpShare).toBeCloseTo(2 / 3);
    expect([r.inputTokens, r.cacheReadTokens, r.outputTokens, r.turns]).toEqual([15, 100, 7, 4]);
  });
  it('treats a missing result as an error', () => {
    expect(parseTranscript('', 1, null).isError).toBe(true);
  });
});

describe('arms', () => {
  it('gives the baseline no MCP server and the others exactly one', () => {
    expect(armSetup('grep-baseline', '', '/c').config.mcpServers).toEqual({});
    const u = armSetup('ulsp', '/b/ulsp', '/c');
    expect(Object.keys(u.config.mcpServers)).toEqual(['ulsp']);
    expect(u.config.mcpServers.ulsp?.args).toEqual(['serve', '--mcp', '--no-daemon']);
    expect(u.config.mcpServers.ulsp?.env).toEqual({
      XDG_CACHE_HOME: '/c',
      ULSP_NO_UPDATE_CHECK: '1',
    });
    expect(armSetup('codegraph', '', '/c').mcpPrefix).toBe('mcp__codegraph__');
  });
});

describe('the checked-in suites', () => {
  it('validate against the corpus manifest', async () => {
    const { suites, errors } = await loadSuites();
    expect(errors).toEqual([]);
    expect(suites.length).toBeGreaterThan(0);
  });
});

it('discovers the latest dated eval report alongside unrelated files', () => {
  const dir = mkdtempSync(join(tmpdir(), 'ulsp-eval-discovery-'));
  try {
    writeFileSync(join(dir, 'README.md'), 'notes');
    const day = join(dir, '2026-12-08');
    mkdirSync(day);
    writeFileSync(join(day, 'evals.json'), '[]');
    mkdirSync(join(dir, '2026-12-09'));
    expect(latestEvals(dir)).toBe(join(day, 'evals.json'));
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});
