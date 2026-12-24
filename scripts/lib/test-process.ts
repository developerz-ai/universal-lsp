/**
 * One process of a test binary, and what became of each test it was asked for.
 *
 * The suite itself says which test it is in (tests/support/test_record.cpp), a line as each begins
 * and one as it ends, to a file that outlives it. So a crash or a hang has the name of its test,
 * and those after it are known not to have run: scripts/ctest.ts gives them another process.
 */
import { existsSync, readFileSync, statSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';

import type { Test } from './ctest-list.ts';
import { measured } from './measured.ts';
import { scratchDir } from './scratch.ts';

/** Seconds of silence after which a test hangs. A CI job has 20 to 30 minutes: it is named before. */
export const HANG_SECONDS = 600;
/** The variable that names the record file (test_record.cpp reads it). */
const RECORD_ENV = 'ULSP_TEST_RECORD';

export class TestRecordError extends Error {
  constructor(message: string) {
    super(message);
    this.name = 'TestRecordError';
  }
}

/** A test that ran to its end, whatever that was. */
export interface Ended {
  outcome: 'passed' | 'failed' | 'skipped';
  wall: number;
  /** User + system, every thread and reaped child. Undefined on Windows, which cannot tell. */
  cpu?: number;
}

export interface Recorded {
  ended: Map<string, Ended>;
  /** Begun, and never ended: the process died or was stopped in it. */
  open?: string;
}

const OUTCOMES: readonly unknown[] = ['passed', 'failed', 'skipped'];
const isSeconds = (word: string | undefined) => Number.isFinite(Number(word));

/** Throws for a line it cannot read whole: an unknown outcome would pass, and so would no cost. */
export function parseRecord(text: string): Recorded {
  const ended = new Map<string, Ended>();
  let begun: string | undefined;
  for (const line of text.split('\n').filter(Boolean)) {
    const [verb, name = '', outcome, wall, cpu] = line.split(' ');
    if (verb === 'begin' && begun === undefined) begun = name;
    else if (
      verb === 'end' &&
      begun === name &&
      OUTCOMES.includes(outcome) &&
      isSeconds(wall) &&
      (cpu === '-' || isSeconds(cpu))
    ) {
      ended.set(name, {
        outcome: outcome as Ended['outcome'],
        wall: Number(wall),
        ...(cpu === '-' ? {} : { cpu: Number(cpu) }),
      });
      begun = undefined;
    } else
      throw new TestRecordError(
        `a test record goes '${line}' after ${begun === undefined ? 'no test began' : `'${begun}' began`}: ` +
          'tests/support/test_record.cpp writes a begin and an end for each test, one at a time.',
      );
  }
  return { ended, ...(begun === undefined ? {} : { open: begun }) };
}

export interface ProcessResult extends Recorded {
  /** How it ended, when not with exit code 0. */
  died?: string;
  /** Stopped, for its silence. */
  hung: boolean;
  /** Of the whole process, its start and its exit included. */
  wall: number;
  cpu?: number;
  output: string;
}

/** What `output` says of the gtest `filter`: from its `[ RUN      ]` line to the next one. */
export function outputOf(output: string, filter: string): string {
  const start = output.indexOf(`[ RUN      ] ${filter}\n`);
  if (start < 0) return output;
  const next = output.indexOf('[ RUN      ] ', start + 1);
  return output.slice(start, next < 0 ? undefined : next);
}

/**
 * Runs `tests`, gtests of one binary or a single test of any kind, in one process. `flags` are
 * gtest's. Stopped when no test begins or ends for `hang` seconds.
 */
export async function runProcess(
  tests: readonly Test[],
  env: Record<string, string | undefined> = {},
  flags: readonly string[] = [],
  hang: number = HANG_SECONDS,
): Promise<ProcessResult> {
  const [first] = tests as [Test, ...Test[]];
  using scratch = scratchDir('ulsp-test-');
  const record = join(scratch.dir, 'record');
  let argv = first.argv;
  if (tests.length > 1 || flags.length > 0) {
    // From a file: the names of a thousand tests are longer than a command line may be.
    const file = join(scratch.dir, 'flags');
    const names = tests.map(({ filter }) => filter).join(':');
    writeFileSync(file, `${[`--gtest_filter=${names}`, ...flags].join('\n')}\n`);
    argv = [
      ...argv.filter((word) => !word.startsWith('--gtest_filter=')),
      `--gtest_flagfile=${file}`,
    ];
  }
  let heard = { size: 0, at: 0 };
  const silent = (seconds: number) => {
    const size = statSync(record, { throwIfNoEntry: false })?.size ?? 0;
    if (size !== heard.size) heard = { size, at: seconds };
    return seconds - heard.at > hang;
  };
  const vars = { ...process.env, ...env, ...first.env, [RECORD_ENV]: record };
  const { stopped, ...result } = await measured(
    argv,
    first.cwd,
    vars,
    silent,
    Math.min(1, hang / 4),
  );
  return {
    ...parseRecord(existsSync(record) ? readFileSync(record, 'utf8') : ''),
    ...result,
    hung: stopped,
  };
}
