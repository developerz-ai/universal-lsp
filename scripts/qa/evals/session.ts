/**
 * One headless agent session per arm (`claude -p`), shut off from this machine: the
 * user's CLAUDE.md, hooks, plugins, skills and MCP servers stay out, so an arm has the
 * tools it is named for and nothing else. `bin/qa evals` and `bin/qa tasks` share it.
 */
import type { Arm, RunRecord } from './suite.ts';

const BUILTIN_READ_TOOLS = ['Read', 'Grep', 'Glob'];

export interface ArmSetup {
  /** `--mcp-config` JSON. */
  config: {
    mcpServers: Record<string, { command: string; args: string[]; env?: Record<string, string> }>;
  };
  /** The built-in tools that exist in the session, not only those it may use unasked. */
  tools: string[];
  /** Tool-name prefix of this arm's MCP server, for the adoption rate. */
  mcpPrefix: string | null;
}

export function armSetup(arm: Arm, ulspBinPath: string, cacheHome: string): ArmSetup {
  // Claude Code lists most tools of an MCP server by name only, and loads one with ToolSearch.
  const withMcp = [...BUILTIN_READ_TOOLS, 'ToolSearch'];
  switch (arm) {
    case 'grep-baseline':
      return { config: { mcpServers: {} }, tools: BUILTIN_READ_TOOLS, mcpPrefix: null };
    case 'codegraph':
      return {
        config: { mcpServers: { codegraph: { command: 'codegraph', args: ['serve', '--mcp'] } } },
        tools: withMcp,
        mcpPrefix: 'mcp__codegraph__',
      };
    case 'ulsp':
      return {
        config: {
          mcpServers: {
            ulsp: {
              command: ulspBinPath,
              args: ['serve', '--mcp', '--no-daemon'],
              env: { XDG_CACHE_HOME: cacheHome, ULSP_NO_UPDATE_CHECK: '1' },
            },
          },
        },
        tools: withMcp,
        mcpPrefix: 'mcp__ulsp__',
      };
  }
}

/**
 * `--setting-sources ''` drops the user's and the project's settings with their hooks and
 * CLAUDE.md, `--strict-mcp-config` every MCP server but the arm's, `--tools` every other
 * built-in: with `--allowedTools` alone a session still saw Bash, and could start `ulsp`.
 */
export function sessionArgv(
  setup: ArmSetup,
  mcpConfig: string,
  question: string,
  opts: { model?: string; maxTurns?: number; instructions?: string } = {},
): string[] {
  const server = setup.mcpPrefix ? [setup.mcpPrefix.replace(/__$/, '')] : [];
  const argv = ['claude', '-p', question, '--output-format', 'stream-json', '--verbose'];
  argv.push('--setting-sources', '', '--strict-mcp-config', '--mcp-config', mcpConfig);
  argv.push('--tools', setup.tools.join(','));
  argv.push('--allowedTools', [...setup.tools, ...server].join(','));
  argv.push('--disable-slash-commands', '--no-session-persistence');
  if (opts.model) argv.push('--model', opts.model);
  if (opts.instructions) argv.push('--append-system-prompt', opts.instructions);
  if (opts.maxTurns) argv.push('--max-turns', String(opts.maxTurns));
  return argv;
}

/** What a Claude Code session tells the commands it starts: not the measured session's business. */
export function sessionEnv(env: Record<string, string | undefined>): Record<string, undefined> {
  const parent =
    /^(CLAUDECODE|CLAUDE_(EFFORT|PID)|CLAUDE_CODE_(ENTRYPOINT|SESSION|CHILD|MESSAGING)\w*)$/;
  return Object.fromEntries(
    Object.keys(env)
      .filter((k) => parent.test(k))
      .map((k) => [k, undefined]),
  );
}

/** Why a finished session did not have its arm's tools, no more and no fewer; null when it did. */
export function armProblem(arm: Arm, record: RunRecord): string | null {
  if (record.tools.length === 0) return 'the session reported no tools: it never started';
  const mcp = record.tools.filter((t) => t.startsWith('mcp__'));
  if (arm === 'grep-baseline') {
    if (mcp.length) return `the baseline had MCP tools: ${mcp.join(', ')}`;
    const other = record.tools.filter((t) => !BUILTIN_READ_TOOLS.includes(t));
    if (other.length)
      return `the baseline had more than ${BUILTIN_READ_TOOLS.join(', ')}: ${other.join(', ')}`;
    return null;
  }
  const foreign = mcp.filter((t) => !t.startsWith(`mcp__${arm}__`));
  if (foreign.length) return `the ${arm} arm had other MCP tools: ${foreign.join(', ')}`;
  return mcp.length ? null : `the ${arm} server gave the session no tool`;
}
