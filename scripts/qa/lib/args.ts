/** `bin/qa` argument parsing: declared flags only — an unknown flag is a usage error, not ignored. */
import { QaError } from './stats.ts';

export interface Parsed {
  positional: string[];
  values: Record<string, string>;
  switches: Set<string>;
}

/** `valued`: flags that take the next argument; `switches`: boolean flags. */
export function parseArgs(args: string[], valued: string[] = [], switches: string[] = []): Parsed {
  const out: Parsed = { positional: [], values: {}, switches: new Set() };
  for (let i = 0; i < args.length; i++) {
    const a = args[i] as string;
    if (!a.startsWith('--')) {
      out.positional.push(a);
    } else if (valued.includes(a)) {
      const v = args[++i];
      if (v === undefined) throw new QaError(`${a} needs a value`);
      out.values[a] = v;
    } else if (switches.includes(a)) {
      out.switches.add(a);
    } else {
      throw new QaError(
        `unknown flag ${a} (known: ${[...valued, ...switches].join(' ') || 'none'})`,
      );
    }
  }
  return out;
}

/** A positive integer flag value, or the default. */
export function intFlag(p: Parsed, flag: string, fallback: number): number {
  const raw = p.values[flag];
  if (raw === undefined) return fallback;
  const n = Number(raw);
  if (!Number.isInteger(n) || n <= 0)
    throw new QaError(`${flag} must be a positive integer, got ${raw}`);
  return n;
}

/** The first positional: how many minutes a run lasts, fractions allowed. It must end. */
export function minutesArg(p: Parsed, command: string, fallback: number): number {
  const raw = p.positional[0];
  if (raw === undefined) return fallback;
  const n = Number(raw);
  if (!Number.isFinite(n * 60_000) || n <= 0)
    throw new QaError(`${command} minutes must be a finite number > 0, got ${raw}`);
  return n;
}
