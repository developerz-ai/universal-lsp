import { describe, expect, it } from 'bun:test';
import { existsSync, readdirSync } from 'node:fs';

import { REPO_ROOT } from './lib/git.ts';
import { type ResultCounts, resultTotals } from './qa/evals/suite.ts';
import { releaseTagPatterns } from './release/release-tags.ts';

/**
 * The README is the first thing a visitor reads and the last thing anyone
 * re-reads. The claims in it that a change elsewhere can make false are pinned
 * here, to the thing that makes them true. Three parts are made of it: the
 * languages, of the page plugins_languages_doc_test holds to the plugins; the
 * numbers, of the baseline the perf gate holds to the binary; the transcript, of
 * the output engine_cli_verbs_test holds to the binary. On drift:
 *
 *   ULSP_REGENERATE=1 bun test scripts/readme.test.ts
 */
const README = `${REPO_ROOT}/README.md`;
const readme = await Bun.file(README).text();
const languagesPage = await Bun.file(`${REPO_ROOT}/docs/plugins/languages.md`).text();
const BASELINE = 'bench/baselines/django.json';

/** The README's part between `<!-- name: ... -->` and `<!-- /name -->` is `rendered`. */
async function expectPart(name: string, rendered: string): Promise<void> {
  const readme = await Bun.file(README).text();
  const open = readme.match(new RegExp(`<!-- ${name}: [^\\n]*-->\\n\\n`));
  const to = readme.indexOf(`\n<!-- /${name} -->`);
  if (!open || to === -1) throw new Error(`README.md lost its <!-- ${name}: --> markers`);
  const from = (open.index as number) + open[0].length;
  const made = readme.slice(0, from) + rendered + readme.slice(to);
  if (process.env.ULSP_REGENERATE === '1') await Bun.write(README, made);
  expect(await Bun.file(README).text()).toBe(made);
}

interface Language {
  id: string;
  tier: string;
  diagnostics: string[];
}

/** The rows of the generated page. */
function languagesOf(page: string): Language[] {
  const rows = page.split('\n').filter((line) => line.startsWith('|'));
  const cells = (row: string) =>
    row
      .split('|')
      .slice(1, -1)
      .map((cell) => cell.trim());
  const header = cells(rows[0] ?? '');
  const column = (row: string[], name: string) => {
    const at = header.indexOf(name);
    if (at === -1) throw new Error(`docs/plugins/languages.md has no column ${name}`);
    return row[at] ?? '';
  };
  return rows.slice(2).map((row) => ({
    id: column(cells(row), 'Language').replaceAll('`', ''),
    tier: column(cells(row), 'Tier'),
    diagnostics: column(cells(row), 'Diagnostics')
      .split(', ')
      .filter((d) => d !== '—'),
  }));
}

const TIERS: [string, string][] = [
  ['semantics', 'types: `x.m()` through what `x` is'],
  ['structure', 'lexical scopes and imports'],
  ['syntax', 'symbols, outline, highlighting; references by name, as candidates'],
];

function table(rows: string[][]): string {
  const widths = (rows[0] ?? []).map((_, c) => Math.max(...rows.map((r) => (r[c] ?? '').length)));
  const line = (row: string[]) =>
    `| ${row.map((cell, c) => cell.padEnd(widths[c] ?? 0)).join(' | ')} |`;
  const [header = [], ...rest] = rows;
  return [line(header), line(widths.map((w) => '-'.repeat(w))), ...rest.map(line)].join('\n');
}

interface AgentResults {
  measured: boolean;
  rows: Array<ResultCounts & { arm: string; right: boolean; missed: string[] }>;
}

function agentPart(results: AgentResults): string {
  const source = '[`evals/results/sidekiq-agent.json`](evals/results/sidekiq-agent.json)';
  const method = '[docs/engine/evals.md](docs/engine/evals.md)';
  if (!results.measured) {
    if (results.rows.length) throw new Error('unmeasured result has answer rows');
    return `A model-in-the-loop eval on sidekiq pinned at \`1b9e2c30c168\` is defined in
[\`evals/suites/sidekiq.json\`](evals/suites/sidekiq.json), with the method in ${method}.
No run has been recorded: ${source} holds no answers or measurements.
This suite does not establish an agent-quality comparison or complete issue #445.
`;
  }
  const rows = ['grep-baseline', 'ulsp'].map((arm) => {
    const selected = results.rows.filter((row) => row.arm === arm);
    if (!selected.length) throw new Error(`measured result is missing ${arm}`);
    const sum = (value: (row: AgentResults['rows'][number]) => number) =>
      selected.reduce((total, row) => total + value(row), 0);
    return [
      arm,
      `${sum((r) => Number(r.right))}/${selected.length}`,
      String(sum((r) => r.missed.length)),
      String(sum((r) => resultTotals(r).toolCalls)),
      String(sum((r) => resultTotals(r).tokens)),
    ];
  });
  return `A model-in-the-loop eval on sidekiq pinned at \`1b9e2c30c168\`: recorded totals from ${source}.
Method: ${method}. These rows describe this run, not a general quality guarantee.

${table([['Arm', 'Right', 'Missed facts', 'Tool calls', 'Tokens'], ...rows])}
`;
}

function languagesPart(languages: Language[]): string {
  const reporting = (kind: string) =>
    languages
      .filter((l) => l.diagnostics.includes(kind))
      .map((l) => l.id)
      .join(', ');
  const rows = TIERS.map(([tier, adds]) => {
    const ids = languages.filter((l) => l.tier === tier).map((l) => l.id);
    return [`\`${tier}\``, adds, String(ids.length), ids.join(', ')];
  });
  return `${languages.length} languages and formats are compiled into the binary:

${table([['Tier', 'Adds', 'Count', 'Languages'], ...rows])}

Diagnostics, each only where it is certain: syntax errors in every language; a call with the wrong
number of arguments in ${reporting('arity')}; a member the class does not have in ${reporting('members')}.
ulsp is not a type checker.
`;
}

type Metrics = Record<string, { value: number; target?: number }>;

function numbersPart(metrics: Metrics): string {
  const metric = (name: string) => {
    const m = metrics[name];
    if (!m) throw new Error(`${BASELINE} has no ${name}`);
    return m;
  };
  const row = (title: string, name: string, show: (v: number) => string) => {
    const { value, target } = metric(name);
    return [title, show(value), target === undefined ? '' : `≤ ${show(target)}`];
  };
  const ms = (v: number) => (v >= 1000 ? `${(v / 1000).toFixed(1)} s` : `${Math.round(v)} ms`);
  const lines = metric('live_anon_mb').value / metric('live_anon_mb_per_mloc').value;
  const rows = [
    ['Metric', 'Measured', 'Ceiling'],
    row('Index it from nothing', 'cold_init_ms', ms),
    row('The same, per million lines', 'cold_init_ms_per_mloc', ms),
    row('`ulsp sync` with nothing changed', 'noop_sync_ms', ms),
    row('`ulsp search`, a new process', 'warm_search_ms', ms),
    row('`ulsp impact`, a new process', 'warm_impact_ms', ms),
    row('One save until the daemon answers with it, median', 'settle_p50_ms', ms),
    row('Daemon memory per million lines', 'live_anon_mb_per_mloc', (v) => `${Math.round(v)} MB`),
    row('Index on disk, against the source', 'cache_ratio', (v) => `${v.toFixed(2)}×`),
  ];
  return `Django, ${lines.toFixed(2)} million lines, on a shared GitHub runner:

${table(rows)}
`;
}

const GOLDENS = 'tests/engine/cli/golden';
const FIXTURE = 'tests/engine/fixtures/polyglot';

/**
 * Each golden as the terminal shows it: the command the suite got it from, then its text. Not a
 * replay of the README, which would make a word changed there a build of the engine.
 */
function answersPart(suite: string, goldens: Array<[file: string, text: string]>): string {
  const runs = [
    ...suite.matchAll(
      / (\w+) = run\(\{([^}]*)\}\);(?:(?!run\()[\s\S])*?expect_golden\("([\w.]+)", \1\.out\)/g,
    ),
  ];
  const shown = goldens.map(([file, text]) => {
    const [, , words] = runs.find(([, , , golden]) => golden === file) ?? [];
    if (words === undefined) throw new Error(`cli_verbs_test.cpp compares no run with ${file}`);
    return `$ ulsp ${words.replaceAll(/[",]/g, '')}\n${text}`;
  });
  return `Real output, for the small project the CLI's own tests run on
([\`${FIXTURE}\`](${FIXTURE})):

\`\`\`console
${shown.join('')}\`\`\`
`;
}

describe('README', () => {
  it('states the number of languages the binary actually ships', async () => {
    const shipped = readdirSync(`${REPO_ROOT}/plugins`).filter((dir) =>
      existsSync(`${REPO_ROOT}/plugins/${dir}/plugin.lua`),
    ).length;
    const settings = await Bun.file(`${REPO_ROOT}/docs/engine/releasing.md`).text();
    const described = settings.match(/"description": "([^"]*)"/)?.[1] ?? '';
    const claims = [
      ...`${readme}${described}`.matchAll(/languages-(\d+)-|\b(\d+) languages\b/g),
    ].map((m) => Number(m[1] ?? m[2]));
    expect(claims.length).toBeGreaterThanOrEqual(3);
    expect(claims.filter((n) => n !== shipped)).toEqual([]);
  });

  it('has the table of the shipped languages and their diagnostics', async () => {
    const languages = languagesOf(languagesPage);
    expect(languages.filter((l) => !TIERS.some(([tier]) => tier === l.tier))).toEqual([]);
    await expectPart('languages', languagesPart(languages));
  });

  it('has the numbers the perf gate holds', async () => {
    const { metrics } = (await Bun.file(`${REPO_ROOT}/${BASELINE}`).json()) as { metrics: Metrics };
    await expectPart('numbers', numbersPart(metrics));
  });

  it('has the output the CLI suite holds the binary to', async () => {
    const read = (path: string) => Bun.file(`${REPO_ROOT}/${path}`).text();
    const goldens = ['search.txt', 'impact.txt', 'path.txt'].map(
      async (file): Promise<[string, string]> => [file, await read(`${GOLDENS}/${file}`)],
    );
    const suite = await read('tests/engine/cli/cli_verbs_test.cpp');
    await expectPart('answers', answersPart(suite, await Promise.all(goldens)));
  });

  it('badges the two products separately: each release filter is a tag pattern release.yml releases from', async () => {
    const filters = [
      ...readme.matchAll(/github\/v\/release\/[\w-]+\/[\w-]+\?filter=([^&"]+)/g),
    ].map((m) => m[1] as string);
    expect(filters.sort()).toEqual(await releaseTagPatterns());
  });

  it('credits the maintainer and has its five badges under the tagline, every other one once', () => {
    const [top = ''] = readme.split('\n`ulsp` is a program that');
    expect(top).toContain('</strong></p>\n\n<p align="center">Maintained by <a href="https://www.');
    const badges = (part: string) => [...part.matchAll(/<img alt="([^"]+)"/g)].map((m) => m[1]);
    expect(badges(top)).toEqual([
      'CI',
      'ulsp release',
      'npm version',
      `${languagesOf(languagesPage).length} languages`,
      'Engine license: Apache-2.0',
    ]);
    const images = [...readme.matchAll(/<img [^>]*src="(https:[^"]+)"/g)].map((m) => m[1]);
    expect(new Set(images).size).toBe(images.length);
    for (const elsewhere of ['pkgs/container/ulsp', 'graph--lite-MIT', 'filter=graph-lite-v']) {
      expect(readme).toContain(elsewhere);
    }
  });

  it('shows only verbs the CLI has, in its terminal transcript', async () => {
    const verbs = await Bun.file(`${REPO_ROOT}/docs/engine/cli.md`).text();
    const shown = [...readme.matchAll(/^\$ ulsp ([a-z-]+)/gm)].map((m) => m[1] as string);
    expect(shown.length).toBeGreaterThan(0);
    expect(shown.filter((verb) => !verbs.includes(`usage: ulsp ${verb} `))).toEqual([]);
  });

  it('says on the first screen what ulsp is, what the repository is called, and one thing to paste', () => {
    const screen = readme.split('\n').slice(0, 55).join('\n');
    expect(screen).toContain('`ulsp` is a program that');
    expect(screen).toContain('Universal LSP (`universal-lsp`) is this repository');
    expect(screen.match(/^```/gm)).toHaveLength(2);
  });

  it('renders the agent comparison from recorded rows, not keywords in a link', async () => {
    await expectPart(
      'agent',
      agentPart(await Bun.file(`${REPO_ROOT}/evals/results/sidekiq-agent.json`).json()),
    );
  });

  it('renders both measured arms with actual totals and rejects missing arms', () => {
    const row = { right: true, missed: [], toolCalls: 3, tokens: 100 };
    const results = {
      measured: true,
      rows: [
        { arm: 'grep-baseline', ...row },
        { arm: 'ulsp', ...row, right: false, missed: ['definition'], tokens: 40 },
      ],
    };
    const rendered = agentPart(results);
    expect(rendered).toContain(
      table([
        ['Arm', 'Right', 'Missed facts', 'Tool calls', 'Tokens'],
        ['grep-baseline', '1/1', '0', '3', '100'],
        ['ulsp', '0/1', '1', '3', '40'],
      ]),
    );
    expect(rendered).not.toContain('No run');
    expect(() => agentPart({ measured: true, rows: [] })).toThrow('missing grep-baseline');
  });

  it('renders record-only counts identically to flattened counts', () => {
    const row = { right: true, missed: [], toolCalls: 3, tokens: 100 };
    const arms = ['grep-baseline', 'ulsp'];
    const record = {
      toolCalls: { Read: 1, Grep: 2 },
      inputTokens: 40,
      outputTokens: 10,
      cacheReadTokens: 50,
    };
    expect(
      agentPart({
        measured: true,
        rows: arms.map((arm) => ({ arm, right: true, missed: [], record })),
      }),
    ).toBe(agentPart({ measured: true, rows: arms.map((arm) => ({ arm, ...row })) }));
  });

  it('leads with the entry to share, a first answer, install, the transcript, the numbers and the comparison, in that order', () => {
    const order = [
      '## For everyone who works on your repository',
      '## A first answer in under a minute',
      '## Install',
      '## What it answers',
      '## Numbers',
      '## How it compares',
    ];
    const at = order.map((heading) => readme.indexOf(`\n${heading}\n`));
    expect(at).not.toContain(-1);
    expect(at).toEqual([...at].sort((a, b) => a - b));
    expect(readme).toContain('docs/engine/performance.md');
  });
});
