#!/usr/bin/env bun
/**
 * A few questions, end to end, to the binary that ships. The suite runs on a dev build with a
 * shared runtime; what users get is optimised, stripped and static, another binary in all but
 * its source. It has to index the CLI's fixture project, answer `search`, `relations` and
 * `impact` with the very text the suite's goldens hold, and serve MCP over stdio until its input
 * ends.
 *
 *   bun run scripts/binary-smoke.ts [--release] [<binary>]      default: build/release/ulsp
 *
 * --release: it is to be one that people install, so it must know that it is a release. One built
 * without its commit takes itself for a development build and never updates itself (ADR 0033):
 * nobody would notice, and no later release could reach it.
 *
 * release.yml runs it on every target it ships, on that target's own system, before anything
 * is packaged; ci.yml and `bin/check` on the release preset.
 */
import { cpSync } from 'node:fs';
import { join, resolve } from 'node:path';

import { cli } from './lib/cli.ts';
import { run } from './lib/cmd.ts';
import { REPO_ROOT } from './lib/git.ts';
import { fail, ok } from './lib/log.ts';
import { scratchDir } from './lib/scratch.ts';

const FIXTURE = 'tests/engine/fixtures/polyglot';
const GOLDENS = 'tests/engine/cli/golden';

/** As tests/engine/cli/cli_verbs_test.cpp runs them. */
const QUESTIONS: Array<[args: string[], golden: string]> = [
  [['search', 'parse', 'config'], 'search.txt'],
  [['relations', 'src/config.ts:parseConfig'], 'relations.txt'],
  [['impact', 'open_store'], 'impact.txt'],
];

const REQUESTS = [
  {
    id: 1,
    method: 'initialize',
    params: {
      protocolVersion: '2025-06-18',
      capabilities: {},
      clientInfo: { name: 'smoke', version: '1' },
    },
  },
  { method: 'notifications/initialized' },
  { id: 2, method: 'tools/call', params: { name: 'status', arguments: {} } },
];

interface Reply {
  id?: number;
  result?: { serverInfo?: { name?: string; version?: string }; content?: { text?: string }[] };
}

interface Status {
  data?: { updates?: { automatic?: boolean; held_by?: string } };
}

class SmokeError extends Error {}

/** Throws a SmokeError naming the first thing `binary` does not do. */
async function smoke(binary: string, release: boolean): Promise<string> {
  using scratch = scratchDir('ulsp-binary-smoke-');
  const repo = join(scratch.dir, 'repo');
  cpSync(join(REPO_ROOT, FIXTURE), repo, { recursive: true });
  const env = {
    ...process.env,
    XDG_CACHE_HOME: join(scratch.dir, 'cache'),
    XDG_STATE_HOME: join(scratch.dir, 'state'),
  };
  const ask = async (args: string[], stdin?: string) => {
    const res = await run([binary, ...args], repo, env, stdin);
    if (res.code !== 0)
      throw new SmokeError(`\`ulsp ${args.join(' ')}\` exited ${res.code}:\n${res.stderr}`);
    return res.stdout;
  };

  const version = (await ask(['--version'])).trim();
  await ask(['init', '--no-marker']);
  for (const [args, golden] of QUESTIONS) {
    const said = await ask(args);
    const held = await Bun.file(join(REPO_ROOT, GOLDENS, golden)).text();
    if (said !== held)
      throw new SmokeError(
        `\`ulsp ${args.join(' ')}\` does not answer as the suite's build does.\n` +
          `--- ${GOLDENS}/${golden}\n${held}--- ${binary}\n${said}`,
      );
  }

  const input = REQUESTS.map((r) => `${JSON.stringify({ jsonrpc: '2.0', ...r })}\n`).join('');
  const output = await ask(['serve', '--mcp', '--no-daemon'], input);
  const replies = output
    .split('\n')
    .filter(Boolean)
    .map((line) => JSON.parse(line) as Reply);
  const reply = (id: number) => replies.find((r) => r.id === id)?.result;
  const server = reply(1)?.serverInfo;
  if (server?.name !== 'ulsp' || server.version !== version)
    throw new SmokeError(`MCP initialize did not answer as ulsp ${version}:\n${output}`);
  if (!reply(2)?.content?.[0]?.text?.startsWith('status: ok'))
    throw new SmokeError(`the MCP status tool did not answer ok:\n${output}`);
  if (release) {
    // Exit 1: no daemon runs. It says what holds updates all the same.
    const alone = { ...env, XDG_RUNTIME_DIR: scratch.dir };
    const { stdout } = await run([binary, 'daemon', 'status', '--json'], repo, alone);
    const updates = (JSON.parse(stdout || '{}') as Status).data?.updates;
    if (typeof updates?.automatic !== 'boolean' || updates.held_by === 'development_build')
      throw new SmokeError(
        `it takes itself for a development build, which never updates itself: ${stdout}` +
          'build it with -DULSP_COMMIT=<commit>',
      );
  }
  return version;
}

const { args, switches } = cli({
  usage: 'bun run scripts/binary-smoke.ts [--release] [<binary>]',
  about: 'Index a small project with a built binary, question it, and speak MCP to it.',
  switches: ['--release'],
  args: [0, 1],
});
const binary = args[0] ?? 'build/release/ulsp';
// Absolute: it runs in the fixture's directory.
const executable = resolve(REPO_ROOT, binary);
if (!(await Bun.file(executable).exists())) {
  fail(`${binary} not found — build it first: cmake --build --preset release`);
  process.exit(2);
}
try {
  ok(
    `${binary}: ulsp ${await smoke(executable, switches.has('--release'))} indexes, answers and serves MCP`,
  );
} catch (error) {
  if (!(error instanceof SmokeError)) throw error;
  fail(`${binary}: ${error.message}`);
  process.exit(1);
}
