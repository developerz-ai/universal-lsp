// The questions `engine_mcp_replay` puts to two builds (tests/engine/mcp/replay_bench.cpp).
//
//   bun run bench/replay_calls.ts <checkout> <gin|alamofire|excalidraw|okhttp|tokio|django> [names]
//
// The names are those of bench/open_projects_bench.ts, by its rule and as many as asked for (40),
// and each is asked about in the ways an agent does: by name alone, in words, and of its uses.
import { cli } from '../scripts/lib/cli.ts';
import { REPOS } from './codegraph_bench.ts';
import { pickNames } from './open_projects_bench.ts';
import { readSources } from './questions.ts';

/** `closeIfUnusable` and `close_if_unusable` in words. */
export const inWords = (name: string) =>
  name
    .replace(/([a-z0-9])([A-Z])/g, '$1 $2')
    .replaceAll('_', ' ')
    .trim()
    .toLowerCase();

/** What is asked about one name: the tool and its arguments. */
export function callsAbout(name: string): { name: string; arguments: object }[] {
  const uses = (direction: string, more = {}) => ({
    name: 'relations',
    arguments: { handle: name, direction, ...more },
  });
  return [
    { name: 'explore', arguments: { query: name } },
    { name: 'explore', arguments: { query: `how does ${inWords(name)} work` } },
    uses('callers', { allow_heuristic: true }),
    uses('callers'),
    uses('references'),
    uses('callees'),
    uses('tests'),
    { name: 'symbol', arguments: { handle: name } },
    { name: 'search', arguments: { query: name } },
  ];
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run bench/replay_calls.ts <checkout> <repository> [names]',
    about: 'Prints the calls that engine_mcp_replay makes of a project, one a line.',
    args: [2, 3],
  });
  const [checkout = '', repo = '', names = '40'] = args;
  const known = REPOS.find(({ dir }) => dir === repo);
  if (!known) throw new Error(`no repository '${repo}': ${REPOS.map((r) => r.dir).join(', ')}`);
  for (const name of pickNames(readSources(checkout, known.ext), Number(names)))
    for (const call of callsAbout(name)) console.log(JSON.stringify(call));
}
