/**
 * How a script reads its arguments. `scripts/format.ts --help` once reformatted the
 * whole tree: a script that looks for the flags it knows ignores the rest and acts.
 * Here an unknown flag stops the run and `--help` answers without one.
 */
import { fail } from './log.ts';

export interface Usage {
  /** What to type, without options nobody needs to see: `bin/fmt [--check] [files...]`. */
  usage: string;
  about: string;
  /** Flags that stand alone. */
  switches?: string[];
  /** Flags that take the next argument. */
  valued?: string[];
  /** The least and the most plain arguments. None by default. */
  args?: [min: number, max: number];
}

export interface Parsed {
  args: string[];
  switches: Set<string>;
  values: Record<string, string>;
}

export class UsageError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'UsageError';
  }
}

export const wantsHelp = (argv: string[]) => argv.includes('--help') || argv.includes('-h');

export function parseArgs(argv: string[], spec: Usage): Parsed {
  const { switches = [], valued = [], args: [min, max] = [0, 0] } = spec;
  const out: Parsed = { args: [], switches: new Set(), values: {} };
  for (let i = 0; i < argv.length; i++) {
    const arg = argv[i] as string;
    if (!arg.startsWith('-')) out.args.push(arg);
    else if (switches.includes(arg)) out.switches.add(arg);
    else if (valued.includes(arg)) {
      i += 1;
      const value = argv[i];
      if (value === undefined) throw new UsageError(`${arg} needs a value`);
      out.values[arg] = value;
    } else throw new UsageError(`unknown flag ${arg}`);
  }
  if (out.args.length < min) throw new UsageError('an argument is missing');
  if (out.args.length > max) throw new UsageError(`unexpected argument '${out.args[max]}'`);
  return out;
}

/** Print what is wrong with the command line, how to type it, and stop. */
export function usageExit(message: string, usage: string): never {
  fail(`${message}. Nothing was done.\n   usage: ${usage}`);
  process.exit(2);
}

/** This script's arguments; `--help` and a wrong one end the process here. */
export function cli(spec: Usage, argv: string[] = process.argv.slice(2)): Parsed {
  if (wantsHelp(argv)) {
    console.log(`usage: ${spec.usage}\n\n${spec.about}`);
    process.exit(0);
  }
  try {
    return parseArgs(argv, spec);
  } catch (error) {
    if (!(error instanceof UsageError)) throw error;
    usageExit(error.message, spec.usage);
  }
}
