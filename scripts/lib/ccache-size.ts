/**
 * ccache keeps 5 GiB unless somebody configured it, and every checkout of this repository
 * shares that cache. One build of the dev, release and ASan trees is several thousand objects,
 * so a second branch evicts the first one's: measured on 2026-12-16, 2 226 evictions and 42%
 * hits over five worktrees, where a rebuild should hit nearly always. `bin/check` and `bin/dev`
 * raise the default; a size anybody chose, in a file or the environment, stays.
 *
 * A configuration file can be there and not be read: with CCACHE_DIR set, ccache looks for
 * ccache.conf in that directory and no longer in ~/.config/ccache.
 */
import { run } from './cmd.ts';

export const CCACHE_MAXSIZE = '20G';

/** Is the limit in `ccache --show-config` ccache's own default? */
export const isDefaultSize = (showConfig: string): boolean =>
  /^\(default\) max_size = /m.test(showConfig);

/** The variable to build with; none when ccache is missing or its size was chosen. */
export async function ccacheEnv(
  env: Record<string, string | undefined> = process.env,
): Promise<Record<string, string>> {
  if (Bun.which('ccache', { PATH: env.PATH ?? '' }) === null) return {};
  const config = await run(['ccache', '--show-config'], undefined, env);
  return config.code === 0 && isDefaultSize(config.stdout) ? { CCACHE_MAXSIZE } : {};
}
