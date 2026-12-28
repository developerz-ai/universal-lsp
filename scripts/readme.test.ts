import { describe, expect, it } from 'bun:test';
import { existsSync, readdirSync } from 'node:fs';

import { REPO_ROOT } from './lib/git.ts';
import { releaseTagPatterns } from './release/release-tags.ts';

/**
 * The README is the first thing a visitor reads and the last thing anyone
 * re-reads. The claims in it that a change elsewhere can make false are pinned
 * here, to the thing that makes them true. Four parts are made of it: the
 * languages, of the page plugins_languages_doc_test holds to the plugins; the
 * numbers, of the baseline the perf gate holds to the binary; the transcript, of
 * the output engine_cli_verbs_test holds to the binary; the comparison, of the
 * page that says how it was measured. On drift:
 *
 *   ULSP_REGENERATE=1 bun test scripts/readme.test.ts
 */
const README = `${REPO_ROOT}/README.md`;
const readme = await Bun.file(README).text();
const languagesPage = await Bun.file(`${REPO_ROOT}/docs/plugins/languages.md`).text();
const BASELINE = 'bench/baselines/django.json';

/** The part of `page` between `<!-- name: ... -->` and `<!-- /name -->` is `rendered`. */
async function expectPart(name: string, rendered: string, page = README): Promise<void> {
  const text = await Bun.file(page).text();
  const open = text.match(new RegExp(`<!-- ${name}: [^\\n]*-->\\n\\n`));
  const to = text.indexOf(`\n<!-- /${name} -->`);
  if (!open || to === -1) throw new Error(`${page} lost its <!-- ${name}: --> markers`);
  const from = (open.index as number) + open[0].length;
  const made = text.slice(0, from) + rendered + text.slice(to);
  if (process.env.ULSP_REGENERATE === '1') await Bun.write(page, made);
  expect(await Bun.file(page).text()).toBe(made);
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

const COMPARED = 'docs/engine/compared-with-codegraph.md';

/** The page's own beginning, from its title to its first section, without its links to those below. */
function comparedPart(page: string): string {
  const [, begin] = page.match(/^# .*\n\n([\s\S]*?)\n\n## /) ?? [];
  if (!begin?.includes('**Where CodeGraph is ahead:**'))
    throw new Error(`${COMPARED}: no beginning`);
  const plain = begin.replaceAll(/\[([^\]]+)\]\(#[^)]+\)/g, '$1');
  const cells = (row: string) =>
    row
      .split('|')
      .slice(1, -1)
      .map((cell) => cell.trim());
  const rows = plain.split('\n').filter((line) => line.startsWith('|'));
  const [header = '', , ...rest] = rows;
  return `${plain.replace(rows.join('\n'), table([header, ...rest].map(cells)))}\n`;
}

const REAL_PROJECTS = `${REPO_ROOT}/docs/engine/real-projects.md`;
const SCIP = 'tests/corpus/scip/baseline.json';

type Accuracy = Record<'recall' | 'precision', number>;

/** One row a project that a compiler's own index judges (bin/qa scip). */
function accuracyPart(
  baseline: Record<string, { references: Accuracy; certain: { adjusted: number } }>,
  languages: Map<string, string[]>,
): string {
  const percent = (v: number) => `${(v * 100).toFixed(1)} %`;
  const rows = Object.entries(baseline).map(([name, row]) => [
    name,
    (languages.get(name) ?? []).join(', '),
    percent(row.certain.adjusted),
    percent(row.references.precision),
    percent(row.references.recall),
  ]);
  return `${table([
    ['Project', 'Language', 'Certain edges right', 'References right', 'References found'],
    ...rows,
  ])}
`;
}

const BIG = 'tests/corpus/big.json';

type BigRow = { name: string; language: string; url: string; commit: string; symbols: string[] };

const bigProjects = async (): Promise<BigRow[]> =>
  (await Bun.file(`${REPO_ROOT}/${BIG}`).json()).projects;

/** One row a project that `bin/qa big` runs on. */
function projectsPart(projects: BigRow[]): string {
  const rows = projects.map((p) => [
    `[${p.name}](${p.url})`,
    p.language,
    `\`${p.commit.slice(0, 12)}\``,
    p.symbols.map((symbol) => `\`${symbol}\``).join(', '),
  ]);
  return `${projects.length} projects:

${table([['Project', 'Written in', 'Commit', 'Asked about'], ...rows])}
`;
}

describe('the page on real projects', () => {
  it('has the projects of the list, and the README their number', async () => {
    const projects = await bigProjects();
    await expectPart('projects', projectsPart(projects), REAL_PROJECTS);
    expect(readme).toContain(`run on ${projects.length} large public repositories`);
  });

  it('has the accuracy that bin/qa scip is held to', async () => {
    const { comment: _, ...baseline } = await Bun.file(`${REPO_ROOT}/${SCIP}`).json();
    const { repos } = await Bun.file(`${REPO_ROOT}/tests/corpus/manifest.json`).json();
    const languages = new Map<string, string[]>(
      repos.map((r: { name: string; languages: string[] }) => [r.name, r.languages]),
    );
    await expectPart('accuracy', accuracyPart(baseline, languages), REAL_PROJECTS);
  });
});

it('docs/engine/stability.md names every part of a plugin that the schema calls provisional', async () => {
  const [schema, stability] = await Promise.all(
    ['docs/plugins/schema.md', 'docs/engine/stability.md'].map((p) =>
      Bun.file(`${REPO_ROOT}/${p}`).text(),
    ),
  );
  const top = schema?.match(/## Top level\n([\s\S]*?)\n## /)?.[1] ?? '';
  const keys = [...top.matchAll(/^\| `(\w+)` .*\| provisional \|/gm)].map((m) => m[1]);
  expect(keys).toContain('types');
  const row = stability?.match(/^\| (.*?) +\| provisional: any minor release \|$/m)?.[1] ?? '';
  expect(keys.filter((key) => !row.includes(`\`${key}\``))).toEqual([]);
});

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

  it('has the comparison as its page begins, with where the other is ahead', async () => {
    const page = await Bun.file(`${REPO_ROOT}/${COMPARED}`).text();
    await expectPart('compared', comparedPart(page));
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
