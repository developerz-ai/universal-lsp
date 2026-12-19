/**
 * A stand-in for `gh` in the tests of bin/pr: it records each call and answers from a
 * function the test writes. Its clock moves only when something sleeps.
 */
import type { RunResult } from './cmd.ts';
import type { Deps } from './gh.ts';
import { scratchDir } from './scratch.ts';

/** An object answers as gh's JSON on stdout, a string as raw stdout, a RunResult as is. */
export type Answer = RunResult | string | object;

export interface FakeGh {
  deps: Deps;
  calls: string[][];
  out: string[];
  err: string[];
  slept: number[];
  /** Move the clock, as a slow call would. */
  advance(ms: number): void;
}

export const failure = (stderr: string, code = 1): RunResult => ({ code, stdout: '', stderr });

const isResult = (answer: Answer): answer is RunResult =>
  typeof answer === 'object' && answer !== null && 'code' in answer && 'stderr' in answer;

export function fakeGh(answer: (args: string[]) => Answer): FakeGh {
  let clock = 0;
  const fake: FakeGh = {
    calls: [],
    out: [],
    err: [],
    slept: [],
    deps: undefined as never,
    advance: (ms) => {
      clock += ms;
    },
  };
  fake.deps = {
    gh: async (args) => {
      fake.calls.push(args);
      const given = answer(args);
      if (isResult(given)) return given;
      const stdout = typeof given === 'string' ? given : JSON.stringify(given);
      return { code: 0, stdout, stderr: '' };
    },
    sleep: async (ms) => {
      fake.slept.push(ms);
      clock += ms;
    },
    now: () => clock,
    out: (line) => fake.out.push(line),
    err: (line) => fake.err.push(line),
    // A checkout of its own per fake, removed when the test process ends.
    lockRoot: scratchDir('ulsp-pr-fake-').dir,
    platform: process.platform,
  };
  return fake;
}

/** Whether `args` is a GraphQL call whose document contains `word`. */
export const graphqlWith = (args: string[], word: string) =>
  args[0] === 'api' &&
  args[1] === 'graphql' &&
  args.some((arg) => arg.startsWith('query=') && arg.includes(word));

/** The value of `-f name=value` / `-F name=value` in a GraphQL call. */
export const variable = (args: string[], name: string) =>
  args.find((arg) => arg.startsWith(`${name}=`))?.slice(name.length + 1);
