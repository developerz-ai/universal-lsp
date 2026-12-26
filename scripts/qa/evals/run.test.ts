import { describe, expect, it } from 'bun:test';
import { mkdirSync, writeFileSync } from 'node:fs';
import { join } from 'node:path';
import { scratchDir } from '../../lib/scratch.ts';
import { evalsMain, loadSuites } from './run.ts';

describe('evalsMain report retention', () => {
  for (const [answer, failedAt] of [
    ['', 2],
    [' \t\r\n', 2],
    ['\u0085\uFEFF', 2],
    [' \t\r\n', 1],
    ['an answer', -1],
  ] as const) {
    it(`writes every result with answer ${JSON.stringify(answer)} at call ${failedAt}`, async () => {
      using scratch = scratchDir('ulsp-eval-retention-');
      const source = join(scratch.dir, 'source');
      mkdirSync(source);
      writeFileSync(join(source, 'file.rb'), 'def example; end\n');
      const { suites } = await loadSuites();
      const cases = suites.find((s) => s.name === 'sidekiq')?.cases.slice(0, 3);
      if (!cases || cases.length !== 3) throw new Error('missing sidekiq cases');
      let calls = 0;
      const code = await evalsMain(
        ['--suite', 'sidekiq', '--arm', 'grep-baseline', '--limit', '3'],
        {
          hasCli: async () => true,
          target: async () => ({ name: 'sidekiq', root: source, pin: 'fixture' }),
          outDir: () => scratch.dir,
          call: async (argv) => {
            const index = calls++;
            return {
              argv,
              code: 0,
              signal: null,
              stderr: '',
              ms: 10,
              rssKib: null,
              cpuMs: null,
              timedOut: false,
              stdout: [
                {
                  type: 'system',
                  subtype: 'init',
                  tools: index === failedAt ? [] : ['Read', 'Grep', 'Glob'],
                },
                {
                  type: 'result',
                  subtype: 'success',
                  is_error: false,
                  result: index === failedAt ? answer : `answer ${index}`,
                  total_cost_usd: 0.01,
                  usage: { input_tokens: 100, output_tokens: 10 },
                },
              ]
                .map((event) => JSON.stringify(event))
                .join('\n'),
            };
          },
        },
      );
      expect(calls).toBe(3);
      expect(code).toBe(failedAt < 0 ? 0 : 1);
      const rows = await Bun.file(join(scratch.dir, 'evals.json')).json();
      expect(rows).toHaveLength(3);
      for (const [index, c] of cases.entries()) {
        expect(rows[index]).toMatchObject({
          suite: 'sidekiq',
          case: c.id,
          arm: 'grep-baseline',
          record: {
            answer: index === failedAt ? answer : `answer ${index}`,
            isError: index === failedAt,
            costUsd: 0.01,
            inputTokens: 100,
            outputTokens: 10,
          },
        });
      }
    });
  }
});
