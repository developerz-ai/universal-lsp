/**
 * Agent-facing docs name only commands, presets and paths that exist.
 *
 * The primary developer is an agent: it runs the command the doc prints. A doc
 * that says `bin/dev fuzz` or `--preset msan` costs a turn per reader and teaches
 * the agent to distrust every other line. Scanned: `.claude/**`, CLAUDE.md,
 * AGENTS.md where it says something else, and `docs/**` (not docs/plans — plans
 * are dated snapshots — nor CHANGELOG).
 *
 * Checked, inside backticks and fenced blocks:
 *   `bin/dev <sub>`          <sub> is in scripts/dev.ts's COMMANDS
 *   `bin/dev build <preset>` <preset> is a configure preset
 *   `bin/check --<flag>`     <flag> is read by scripts/check.ts
 *   `--preset X`             X is a preset in CMakePresets.json
 * Checked, inside inline backticks only (fences hold arbitrary output):
 *   repo-relative file paths (a `/`, an extension, a real top-level dir) exist.
 *   A trailing `:123` / `:12-30` line reference is stripped first. A path also
 *   resolves as an include path (`engine/cache/x.hpp` → `engine/include/engine/
 *   cache/x.hpp`) or relative to the doc that names it.
 * An agent, a command and a skill have frontmatter that is YAML, and stay in the budgets of
 * .claude/README.md: each is read whole when it is used.
 * And CLAUDE.md stays under ROOT_CHARS: every session and most subagents load it whole.
 * AGENTS.md, which other agents read, is a link to it: a tool that writes a file in its place
 * (`sed -i` does) would leave two texts that drift apart.
 */
import { existsSync, readdirSync, readFileSync } from 'node:fs';
import { Glob } from 'bun';

import { REPO_ROOT } from '../lib/git.ts';
import { type Finding, lines } from '../lib/guard.ts';

export const name = 'agent-docs';
export const describe =
  'agent docs name real bin/dev subcommands, bin/check flags, presets, paths, and are short';

// .claude/ by its own subdirectories, never `.claude/**`: that would descend into
// every agent checkout under .claude/worktrees/ (another branch's docs, and one
// more copy of the repo's Markdown per agent).
const SCAN = [
  '.claude/*.md',
  '.claude/{agents,commands,skills}/**/*.md',
  'CLAUDE.md',
  'AGENTS.md',
  'docs/**/*.md',
];
const SKIP = /^docs\/(plans|changelog)\/|(^|\/)CHANGELOG\.md$|(^|\/)third_party\//;
/** Docs whose paths point into another repo (`../developerz.ai`), not this one. */
const EXTERNAL_PATHS = new Set(['docs/engine/dz-cutover.md']);
/** Generated or machine-local top-level dirs: a path under one is not a repo claim. */
const NOT_REPO = new Set(['build', 'tmp', 'node_modules', '.git']);

/** Paid by every session and every subagent, before either has read a line of code. */
export const ROOT_CHARS = 10_000;

/** Lines a file may have, by what it is. */
const BUDGETS: [RegExp, number][] = [
  [/^\.claude\/skills\/.*SKILL\.md$/, 50],
  [/^\.claude\/agents\//, 35],
  [/^\.claude\/commands\//, 30],
];

/** What is wrong with an agent, a command or a skill as its reader takes it. */
function readerProblems(rel: string, text: string): string[] {
  const budget = BUDGETS.find(([path]) => path.test(rel))?.[1];
  if (budget === undefined) return [];
  const problems: string[] = [];
  const count = text.trimEnd().split('\n').length;
  if (count > budget) problems.push(`${count} lines, over the budget of ${budget}.`);
  let head: unknown;
  try {
    head = Bun.YAML.parse(/^---\r?\n([\s\S]*?)\r?\n---\r?\n/.exec(text)?.[1] ?? '');
  } catch (error) {
    return [
      ...problems,
      `its frontmatter is no YAML (${(error as Error).message}): quote the value.`,
    ];
  }
  const fields = (head ?? {}) as Record<string, unknown>;
  if (typeof fields.description !== 'string')
    problems.push('its frontmatter has no description, which is what it is chosen by.');
  for (const [key, value] of Object.entries(fields))
    if (typeof value !== 'string') problems.push(`its frontmatter's ${key} is no text: quote it.`);
  const parts = rel.split('/');
  const called = parts.at(-1) === 'SKILL.md' ? parts.at(-2) : parts.at(-1)?.replace(/\.md$/, '');
  if (!rel.startsWith('.claude/commands/') && fields.name !== called)
    problems.push(`it is called '${fields.name}' and its path says '${called}'.`);
  return problems;
}

interface Reality {
  devSubs: Set<string>;
  checkFlags: Set<string>;
  presets: Set<string>;
  topDirs: Set<string>;
}

export async function readReality(root: string): Promise<Reality> {
  // Each entry of COMMANDS spells its own usage (dev.test.ts holds this reading to the list).
  const devSrc = await Bun.file(`${root}/scripts/dev.ts`).text();
  const devSubs = new Set(
    [...devSrc.matchAll(/^ {4}usage: 'bin\/dev ([a-z-]+)/gm)].map((m) => m[1] as string),
  );
  const checkSrc = await Bun.file(`${root}/scripts/check.ts`).text();
  const checkFlags = new Set(
    [...checkSrc.matchAll(/(?:switches|valued): \[([^\]]*)\]/g)]
      .flatMap(([, flags = '']) => [...flags.matchAll(/'(--[a-z-]+)'/g)])
      .map((m) => m[1] as string),
  );
  const presetJson = JSON.parse(await Bun.file(`${root}/CMakePresets.json`).text()) as {
    configurePresets?: { name: string }[];
  };
  const presets = new Set((presetJson.configurePresets ?? []).map((p) => p.name));
  const topDirs = new Set(
    readdirSync(root, { withFileTypes: true })
      .filter((e) => e.isDirectory() && !NOT_REPO.has(e.name))
      .map((e) => e.name),
  );
  return { devSubs, checkFlags, presets, topDirs };
}

const PATH_SHAPE = /^[A-Za-z0-9_.@+-]+(?:\/[A-Za-z0-9_.@+-]+)+\.[A-Za-z0-9]+$/;
const WORD = /^[a-z][a-z-]*$/;
function pathExists(root: string, rel: string, path: string): boolean {
  const top = path.split('/')[0] as string;
  const dir = rel.includes('/') ? rel.slice(0, rel.lastIndexOf('/')) : '.';
  return [path, `${top}/include/${path}`, `${dir}/${path}`].some((c) => existsSync(`${root}/${c}`));
}
const sorted = (s: Set<string>) => [...s].sort().join(', ');

function checkCommands(span: string, r: Reality, report: (msg: string) => void): void {
  const text = span.replace(/\s#.*$/, '');
  for (const m of text.matchAll(/\bbin\/dev(?:\s+([^\s`|&;<>[\]]+))?(?:\s+([^\s`|&;<>[\]]+))?/g)) {
    const sub = m[1];
    if (sub && WORD.test(sub) && !r.devSubs.has(sub)) {
      report(
        `\`bin/dev ${sub}\`: no such subcommand. Real: ${sorted(r.devSubs)} (COMMANDS in scripts/dev.ts).`,
      );
    }
    const arg = m[2];
    if (sub === 'build' && arg && WORD.test(arg) && !r.presets.has(arg)) {
      report(`\`bin/dev build ${arg}\`: no such preset. Real: ${sorted(r.presets)}.`);
    }
  }
  for (const m of text.matchAll(/\bbin\/check\b((?:\s+[^\s`]+)*)/g)) {
    for (const flag of (m[1] ?? '').matchAll(/(?<=\s)(--[a-z][a-z-]*)/g)) {
      const f = flag[1] as string;
      if (!r.checkFlags.has(f)) {
        report(
          `\`bin/check ${f}\`: no such flag. Real: ${sorted(r.checkFlags)} (read in scripts/check.ts).`,
        );
      }
    }
  }
  for (const m of text.matchAll(/--preset[ =]([a-z][a-z0-9-]*)/g)) {
    const p = m[1] as string;
    if (!r.presets.has(p)) {
      report(`\`--preset ${p}\`: no such preset. Real: ${sorted(r.presets)} (CMakePresets.json).`);
    }
  }
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  const r = await readReality(root);

  const textOf = (rel: string) =>
    existsSync(`${root}/${rel}`) ? readFileSync(`${root}/${rel}`, 'utf8') : '';
  const main = textOf('CLAUDE.md');
  const agents = textOf('AGENTS.md');
  if (main.length > ROOT_CHARS) {
    findings.push({
      file: 'CLAUDE.md',
      line: 1,
      message: `${main.length} characters, over the ${ROOT_CHARS} every session pays for. Keep the rule, move its detail to docs/standards/working-here.md. Guard: scripts/lint/agent-docs.ts`,
    });
  }

  // A checkout without links (Windows) has a file that holds the name of the other.
  if (main !== '' && agents.trim() !== 'CLAUDE.md' && agents !== main) {
    findings.push({
      file: 'AGENTS.md',
      line: 1,
      message:
        'is missing, or another text than CLAUDE.md: what it says that CLAUDE.md does not goes there, then ' +
        '`ln -sf CLAUDE.md AGENTS.md`. Guard: scripts/lint/agent-docs.ts',
    });
  }

  for (const pattern of SCAN) {
    for await (const rel of new Glob(pattern).scan({ cwd: root, dot: true })) {
      if (SKIP.test(rel) || (rel === 'AGENTS.md' && agents === main)) continue;
      const external = EXTERNAL_PATHS.has(rel);
      for (const problem of readerProblems(rel, await Bun.file(`${root}/${rel}`).text()))
        findings.push({
          file: rel,
          line: 1,
          message: `${problem} Guard: scripts/lint/agent-docs.ts`,
        });
      let inFence = false;
      (await lines(`${root}/${rel}`)).forEach((text, i) => {
        const report = (message: string) =>
          findings.push({
            file: rel,
            line: i + 1,
            message: `${message} Fix the doc or the command. Guard: scripts/lint/agent-docs.ts`,
          });
        if (text.trimStart().startsWith('```')) {
          inFence = !inFence;
          return;
        }
        if (inFence) {
          checkCommands(text, r, report);
          return;
        }
        const otherRepo = external || text.includes('developerz.ai');
        for (const span of text.matchAll(/`([^`]+)`/g)) {
          const body = (span[1] as string).trim();
          checkCommands(body, r, report);
          const path = body.replace(/:\d+(?:-\d+)?$/, '');
          const top = path.split('/')[0] as string;
          const claimsPath = PATH_SHAPE.test(path) && r.topDirs.has(top);
          // A line naming developerz.ai is describing that repo's tree, not ours.
          if (claimsPath && !otherRepo && !pathExists(root, rel, path)) {
            report(`\`${body}\`: path does not exist (renamed or deleted?).`);
          }
        }
      });
    }
  }
  return findings;
}
