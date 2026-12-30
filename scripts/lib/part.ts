/** One of the parts that a long run is cut into, a runner each: `--part 2/3`. */
import { usageExit } from './cli.ts';
import { parseShard, type Shard, SuiteShardError } from './suite-shards.ts';

/** What `--part` says, or the whole where it is not given; a wrong one ends the script. */
export function partArg(text: string | undefined, usage: string): Shard {
  try {
    return parseShard(text ?? '1/1');
  } catch (error) {
    if (!(error instanceof SuiteShardError)) throw error;
    usageExit(error.message, usage);
  }
}

/** The neighbours in `items` that are the part: each is in one alone, and no two differ by two. */
export const partOf = <T>(items: readonly T[], { index, total }: Shard): T[] =>
  items.slice(
    Math.floor(((index - 1) * items.length) / total),
    Math.floor((index * items.length) / total),
  );
