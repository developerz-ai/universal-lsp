// The public tree names nothing private. This repository is public: no host on our own domain that only our infrastructure uses, no private
// repository or its tracker, no one's home directory, no name of the setup mode that once wrote
// agent files, and none of the private words (the organisation's private CI provider, an adopter).
//
// The private words are never in this file, whole or in parts: two quoted fragments joined in a
// public file are the word to anyone who reads it. They come from the PUBLIC_TREE_PRIVATE_WORDS CI
// secret (comma- or newline-separated). A run without it (a fork's PR, Dependabot's, a local run)
// says it skipped them; this repository's own CI runs set PUBLIC_TREE_PRIVATE_WORDS_REQUIRED=1,
// where an empty secret fails. The setup mode's name is already public, so it is assembled here.
//
// The scan reads `git ls-files`, proves it listed this file and counts what it listed, so a wrong
// root is a failure, never a pass over nothing. `git grep` narrows the tree to the files holding a
// literal some rule needs (reading every file in JavaScript took seconds); each rule's firing
// sample below is proven to pass that filter too. A failure names the file and the rule, never the
// matched text: CI logs are public. Each rule is proven to fire below before it is trusted.

import { expect, setDefaultTimeout, test } from 'bun:test';
import { spawnSync } from 'node:child_process';
import { mkdirSync, mkdtempSync, readFileSync, realpathSync, rmSync, writeFileSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';

// A hang guard, not a speed check: these start real processes, and 5 s is not enough
// for them on a machine with a build in every core.
setDefaultTimeout(60_000);

const ROOT = resolve(import.meta.dir, '..');
const SELF = 'scripts/public-tree.test.ts';
const MIN_TRACKED = 120;

const DOMAIN = ['developerz', 'ai'].join('.');
const PUBLIC_HOSTS = new Set([`www.${DOMAIN}`]);
// A host starts after a delimiter, so a URL-encoded label (`live%20demo-<host>`) is not one.
const OWN_HOST = new RegExp(
  `(?<![%\\w.-])(?:[a-z0-9](?:[a-z0-9-]*[a-z0-9])?\\.)+${DOMAIN.replace('.', '\\.')}\\b`,
  'gi',
);
const ORG = ['developerz', 'ai'].join('-');
// The organisation's public repositories this tree may name.
const PUBLIC_REPOS = new Set([
  'ai-army',
  'ai-designer',
  'ai-gaming-agent-mcp',
  'ai-task-master',
  'bun-on-rails',
  'cairn',
  'claude-and-conquer',
  'claude-task-master',
  'claudes',
  'db-mcp-gateway',
  'fast_rspec',
  'gold-standards-in-ai',
  // The Homebrew tap (public by nature: brew clones it), and `<org>/tap`, brew's
  // shorthand for it in `brew install <org>/tap/ulsp`.
  'homebrew-tap',
  'magik',
  'mcp-ssh',
  'mini',
  'multi-ai-router',
  'nexus-engine',
  'open-mmorpg',
  'open-remote-ssh-tmux',
  'research',
  'tap',
  'tessera',
  'ts23d',
  'ui-debugger-mcp',
  'ultimate',
  'universal-lsp',
  'wurk',
]);
// A GitHub reference to an org repository, after `github.com/` or bare; a registry path is an
// image, and `@org/name` is an npm package in the org's scope.
const ORG_REPO = new RegExp(`(?:github\\.com/|(?<![\\w./@-]))${ORG}/([\\w.-]+)`, 'gi');
// A bare tracker reference to a private repository (`name#12`, `name #12`); `dz` is the platform's shorthand.
const BARE_TRACKER = new RegExp(
  `(?<![\\w./-])(?:infrastructure|${DOMAIN.replace('.', '\\.')}|dz) ?#\\d`,
  'i',
);
// A workspace checkout under someone's home names them (`~/workspace/<owner>/…`); a dotfile path does not.
const WORKSPACE_PATH = /(?:^|[^\w.-])~\/workspace\/[\w-][\w.-]*\//;
// CI's and the tests' generic users are nobody's machine; `linuxbrew` is Homebrew's
// fixed Linux prefix (/home/linuxbrew/.linuxbrew), not a person.
const HOME_PATH =
  /(?:^|[^\w.-])\/(?:home|Users)\/(?!(?:runner|user|app|tester|sdk|someone|u|ubuntu|alice|bob|linuxbrew)\b)[\w.-]+/;
// Listed backwards so no literal here reads as the name.
const SETUP_MODE = new RegExp(
  `(?<![a-z0-9])${['runner', 'dz'].reverse().join('[-_ ]?')}(?![a-z0-9])`,
  'i',
);
const PRIVATE_WORDS_ENV = 'PUBLIC_TREE_PRIVATE_WORDS';
const REQUIRED_ENV = 'PUBLIC_TREE_PRIVATE_WORDS_REQUIRED';

const escapeRegExp = (text: string): string => text.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');

/**
 * `git grep` extended patterns (case-insensitive) that every text breaking a rule matches: each
 * rule's regex needs one of these literals. A superset filter, never the verdict.
 */
export function candidatePatterns(words: readonly string[]): string[] {
  return [
    ORG.replace('-', '[.-]'), // the domain and the org
    '/(home|users)/',
    '~/workspace/',
    ['runner', 'dz'].reverse().join('[-_ ]?'),
    '(infrastructure|dz) ?#[0-9]',
    ...words.map(escapeRegExp),
  ];
}

/**
 * Generated build output is not a claim the public tree makes. A CMake dependency file inside a
 * `CMakeFiles` directory, for example, records absolute compiler paths from the machine that built
 * it; filtering it out is not hiding a leak, because it is a compiler artifact rather than source.
 * The exclusion is by path, so any tracked file with a rule's literal in it is still scanned.
 */
function isGenerated(path: string): boolean {
  // CMake puts every generated file, including compiler dependency lists, under CMakeFiles/.
  // Those paths are machine-specific build output, never a statement this repository publishes.
  if (/(?:^|\/)CMakeFiles\//.test(path)) return true;
  // The runner's codegraph cache is likewise local index output. Its marker names the setup mode
  // that built it; that is a fact about the runner, not a claim made by a source file.
  return /(?:^|\/)\.codegraph\//.test(path);
}

/** The text files under `cwd` (tracked, or every file with `noIndex`) matching any pattern. */
export function candidates(cwd: string, patterns: readonly string[], noIndex = false): string[] {
  const args = ['grep', ...(noIndex ? ['--no-index'] : []), '-I', '-l', '-z', '-i', '-E'];
  for (const pattern of patterns) args.push('-e', pattern);
  const found = spawnSync('git', args, { cwd, encoding: 'utf8', maxBuffer: 64 * 1024 * 1024 });
  // 1 is "nothing matched"; anything else is git failing, and a failed filter is never a pass.
  if (found.status !== 0 && found.status !== 1)
    throw new Error(`git grep failed (status ${found.status}): ${found.stderr}`);
  return found.stdout
    .split('\0')
    .filter((path) => path.length > 0 && (!noIndex || !isGenerated(path)));
}

function wordList(raw: string | undefined): string[] {
  return (raw ?? '')
    .split(/[,\n]/)
    .map((word) => word.trim())
    .filter((word) => word.length > 0);
}

export function privateWords(raw: string | undefined): RegExp[] {
  return wordList(raw).map((word) => new RegExp(escapeRegExp(word), 'i'));
}

/** The private words for this run, or an error when the run must check them and has none. */
export function privateWordsForRun(raw: string | undefined, required: boolean): RegExp[] {
  const words = privateWords(raw);
  if (words.length === 0 && required) {
    throw new Error(
      `${PRIVATE_WORDS_ENV} is empty, and ${REQUIRED_ENV}=1 says this run must check the private words`,
    );
  }
  return words;
}

/** The names of every rule `text` breaks. Never the matched text. */
export function violations(text: string, words: readonly RegExp[]): string[] {
  const rules: string[] = [];
  const hosts = text.match(OWN_HOST) ?? [];
  if (hosts.some((host) => !PUBLIC_HOSTS.has(host.toLowerCase())))
    rules.push('internal host on our own domain');
  if (SETUP_MODE.test(text)) rules.push('setup-mode name');
  if (HOME_PATH.test(text) || WORKSPACE_PATH.test(text)) rules.push("someone's home directory");
  const privateRepo = [...text.matchAll(ORG_REPO)].some(
    (m) =>
      !PUBLIC_REPOS.has(
        (m[1] ?? '')
          .toLowerCase()
          .replace(/\.git$/, '')
          .replace(/\.+$/, ''),
      ),
  );
  if (privateRepo || BARE_TRACKER.test(text)) rules.push('private repository');
  if (words.some((word) => word.test(text))) rules.push('private word (from the secret)');
  return rules;
}

function trackedFiles(): string[] {
  const top = spawnSync('git', ['rev-parse', '--show-toplevel'], { cwd: ROOT, encoding: 'utf8' });
  if (top.status !== 0) throw new Error('git rev-parse --show-toplevel failed');
  if (realpathSync(top.stdout.trim()) !== realpathSync(ROOT))
    throw new Error("git answers for another repository's tree");
  const listed = spawnSync('git', ['ls-files', '-z'], {
    cwd: ROOT,
    encoding: 'utf8',
    maxBuffer: 64 * 1024 * 1024,
  });
  if (listed.status !== 0) throw new Error('git ls-files failed');
  return listed.stdout.split('\0').filter((path) => path.length > 0);
}

test('no tracked file names anything private', () => {
  const words = privateWordsForRun(
    process.env[PRIVATE_WORDS_ENV],
    process.env[REQUIRED_ENV] === '1',
  );
  if (words.length === 0)
    console.warn(`public-tree: ${PRIVATE_WORDS_ENV} is unset or empty, private words not checked`);
  const files = trackedFiles();
  expect(files.includes(SELF)).toBe(true);
  expect(files.length).toBeGreaterThanOrEqual(MIN_TRACKED);
  const suspects = candidates(ROOT, candidatePatterns(wordList(process.env[PRIVATE_WORDS_ENV])));
  const failures: string[] = [];
  for (const path of suspects) {
    const text = readFileSync(join(ROOT, path), 'utf8');
    for (const rule of violations(text, words)) failures.push(`${path}: ${rule}`);
  }
  console.warn(
    `public-tree: ${suspects.length} of ${files.length} tracked files hold a rule's literal, ${words.length} private words`,
  );
  expect(failures).toEqual([]);
});

// The rules, proven to fire before they are trusted on the tree.

test('an internal host fires and the public site passes', () => {
  expect(violations(`url: https://mcp.${DOMAIN}/v1/mcp`, [])).toEqual([
    'internal host on our own domain',
  ]);
  expect(violations(`see https://www.${DOMAIN}`, [])).toEqual([]);
});

test('a private repository or bare tracker fires; public repositories and image paths pass', () => {
  expect(violations(`see ${ORG}/vault#12`, [])).toEqual(['private repository']);
  expect(violations(`(${DOMAIN}#2964, epic #2958)`, [])).toEqual(['private repository']);
  expect(violations(`(${['d', 'z'].join('')}#12)`, [])).toEqual(['private repository']);
  expect(violations(`${ORG}/ui-debugger-mcp#12, github.com/${ORG}/wurk`, [])).toEqual([]);
  expect(violations(`registry.example.com/${ORG}/vault-demo:sha-1`, [])).toEqual([]);
  expect(violations(`npx -y @${ORG}/ulsp-linux-x64`, [])).toEqual([]);
  expect(violations(`github.com/${ORG}/ulsp`, [])).toEqual(['private repository']);
});

test("someone's home directory and the setup mode fire", () => {
  expect(violations(`cd ${['', 'home', 'jane', 'src'].join('/')}`, [])).toEqual([
    "someone's home directory",
  ]);
  expect(violations(`ANDROID_HOME=${['', 'home', 'sdk'].join('/')}`, [])).toEqual([]);
  expect(
    violations(`see ${['~', 'workspace', 'jane', 'repo', 'docs', 'a.md'].join('/')}`, []),
  ).toEqual(["someone's home directory"]);
  expect(violations('keys live in ~/.ssh/ and ~/.config/tool.toml', [])).toEqual([]);
  expect(violations(`a ${['RUNNER', 'DZ'].reverse().join('-')} box`, [])).toEqual([
    'setup-mode name',
  ]);
});

test("every rule's firing sample passes the git grep filter", () => {
  const samples = [
    `url: https://mcp.${DOMAIN}/v1/mcp`,
    `see ${ORG}/vault#12`,
    `(${DOMAIN}#2964, epic #2958)`,
    `(${['D', 'z'].join('')} #12)`,
    `(${['infra', 'structure'].join('')}#3)`,
    `github.com/${ORG.toUpperCase()}/ulsp`,
    `cd ${['', 'Users', 'jane', 'src'].join('/')}`,
    `cd ${['', 'home', 'jane', 'src'].join('/')}`,
    `see ${['~', 'workspace', 'jane', 'repo'].join('/')}`,
    `a ${['RUNNER', 'DZ'].reverse().join('_')} box`,
    'runs on QUIM.tel',
  ];
  const dir = mkdtempSync(join(tmpdir(), 'public-tree-'));
  try {
    samples.forEach((text, i) => {
      writeFileSync(join(dir, `${i}.txt`), `${text}\n`);
    });
    writeFileSync(join(dir, 'clean.txt'), 'keys live in ~/.ssh/ and epic #2958\n');
    // A generated dependency file carrying a machine path must not be scanned: it is compiler
    // output, not a private fact published by this repository.
    const artifact = join(dir, 'CMakeFiles', 'suite.dir', 'source.cpp.o.d');
    mkdirSync(join(artifact, '..'), { recursive: true });
    writeFileSync(artifact, `cd ${['', 'home', 'jane', 'src'].join('/')}\n`);
    // A runner cache marker is local output too, even when it names the setup mode.
    const cacheTag = join(dir, '.codegraph', 'CACHEDIR.TAG');
    mkdirSync(join(cacheTag, '..'), { recursive: true });
    writeFileSync(cacheTag, `a ${['RUNNER', 'DZ'].reverse().join('-')} box\n`);
    const words = privateWords('quim.tel');
    for (const text of samples) expect(violations(text, words)).not.toEqual([]);
    const found = candidates(dir, candidatePatterns(['quim.tel']), true).sort();
    expect(found).toEqual(samples.map((_, i) => `${i}.txt`).sort());
  } finally {
    rmSync(dir, { recursive: true, force: true });
  }
});

test('a private word from the secret fires', () => {
  const words = privateWords(' Quimtel ,\n\nzorblax.io\n');
  expect(words).toHaveLength(2);
  expect(violations('# runs on QUIMTEL', words)).toEqual(['private word (from the secret)']);
  expect(violations('zorblax-io and quim', words)).toEqual([]);
  expect(privateWords(undefined)).toEqual([]);
});

test('a required run without the secret fails', () => {
  expect(() => privateWordsForRun(undefined, true)).toThrow(REQUIRED_ENV);
  expect(() => privateWordsForRun(' , \n', true)).toThrow(REQUIRED_ENV);
  expect(privateWordsForRun(undefined, false)).toEqual([]);
  expect(privateWordsForRun('quimtel', true)).toHaveLength(1);
});

test("CI passes the secret and the required flag to this guard's run", () => {
  // Deleting, commenting out or weakening either line would switch the private-word check off
  // with every test still green, so the step's live (uncommented) lines are matched exactly.
  const ci = readFileSync(join(ROOT, '.github/workflows/ci.yml'), 'utf8');
  const start = ci.indexOf('- name: Guard + detector unit tests\n');
  expect(start).toBeGreaterThanOrEqual(0);
  const end = ci.indexOf('run: bun test scripts/', start);
  expect(end).toBeGreaterThan(start);
  const live = ci
    .slice(start, end)
    .split('\n')
    .filter((line) => !/^\s*#/.test(line));
  expect(
    live.some((line) =>
      /^\s+PUBLIC_TREE_PRIVATE_WORDS: \$\{\{ secrets\.PUBLIC_TREE_PRIVATE_WORDS \}\}\s*$/.test(
        line,
      ),
    ),
  ).toBe(true);
  // The exact condition: a weaker one (`false && '1'`, a renamed repo check) never sets the flag.
  expect(live.map((line) => line.trim())).toContain(
    // biome-ignore lint/suspicious/noTemplateCurlyInString: the GitHub Actions expression, verbatim
    "PUBLIC_TREE_PRIVATE_WORDS_REQUIRED: ${{ (github.event_name != 'pull_request' || github.event.pull_request.head.repo.full_name == github.repository) && github.actor != 'dependabot[bot]' && '1' || '' }}",
  );
});
