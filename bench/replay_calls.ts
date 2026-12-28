// The questions `engine_mcp_replay` puts to two builds (tests/engine/mcp/replay_bench.cpp).
//
//   bun run bench/replay_calls.ts <checkout> <endings> [names]     endings: go, or kt,java, or ts,tsx
//
// Of any checkout in a language that code_only.ts reads: Ruby and C++ are none of them.
// The names are those of bench/open_projects_bench.ts, by its rule and as many as asked for (40),
// and each is asked about in the ways an agent does: by name alone, in words, and of its uses.
import { cli } from '../scripts/lib/cli.ts';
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

/** The calls about `names` functions of a checkout, from its files with one of these endings. */
export function workload(checkout: string, endings: string, names: string) {
  if (!/^\w+(,\w+)*$/.test(endings))
    throw new Error(`the endings are '${endings}', and have to be like go or kt,java`);
  if (!/^[1-9]\d*$/.test(names))
    throw new Error(`the names are '${names}', and have to be a whole number above 0`);
  const sources = readSources(checkout, new RegExp(`\\.(${endings.replaceAll(',', '|')})$`));
  const calls = pickNames(sources, Number(names)).flatMap(callsAbout);
  if (calls.length === 0)
    throw new Error(`no function of ${checkout} is defined once and called from two files`);
  return calls;
}

if (import.meta.main) {
  const { args } = cli({
    usage: 'bun run bench/replay_calls.ts <checkout> <endings> [names]',
    about: 'Prints the calls that engine_mcp_replay makes of a project, one a line.',
    args: [2, 3],
  });
  const [checkout = '', endings = '', names = '40'] = args;
  for (const call of workload(checkout, endings, names)) console.log(JSON.stringify(call));
}
