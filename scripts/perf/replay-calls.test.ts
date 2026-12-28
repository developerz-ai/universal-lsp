import { expect, test } from 'bun:test';
import { mkdirSync, writeFileSync } from 'node:fs';
import { dirname, join } from 'node:path';

import { readSources } from '../../bench/questions.ts';
import { callsAbout, inWords, workload } from '../../bench/replay_calls.ts';
import { runOrThrow } from '../lib/cmd.ts';
import { scratchDir } from '../lib/scratch.ts';

test('a name in words, however it is joined', () => {
  expect(inWords('closeIfUnusable')).toBe('close if unusable');
  expect(inWords('get_fixed_timezone')).toBe('get fixed timezone');
  expect(inWords('_url2Path')).toBe('url2 path');
});

test('every call names a tool and is about the name', () => {
  const calls = callsAbout('open_till');
  expect(new Set(calls.map((call) => call.name))).toEqual(
    new Set(['explore', 'relations', 'symbol', 'search']),
  );
  for (const call of calls) expect(JSON.stringify(call)).toMatch(/open[_ ]till/);
});

/** A checkout with these files, known to git. */
async function checkout(files: Record<string, string>) {
  const { dir } = scratchDir('replay-');
  for (const [path, text] of Object.entries(files)) {
    mkdirSync(dirname(join(dir, path)), { recursive: true });
    writeFileSync(join(dir, path), text);
  }
  await runOrThrow(['git', 'init', '--quiet'], dir);
  await runOrThrow(['git', 'add', '.'], dir);
  return dir;
}

test('any checkout in a language the text search reads has a workload, whatever its name', async () => {
  const uses = 'mergePath(); getPath();';
  const dir = await checkout({
    'src/url.ts': `export function mergePath() {}\nexport function getPath() {}\n${uses}`,
    'src/app.tsx': `import { getPath, mergePath } from './url';\n${uses}`,
    'docs/a.md': 'mergePath()',
  });
  const about = (names: string[]) => names.flatMap((name) => callsAbout(name));
  expect(workload(dir, 'ts,tsx', '40')).toEqual(about(['getPath', 'mergePath']));
  expect(workload(dir, 'ts,tsx', '1')).toEqual(about(['getPath']));
});

test('a workload without a question is refused, and says what is wrong', async () => {
  const dir = await checkout({
    'a.ts': 'export function closeIt() {}',
    'a.rb': 'def close_it() end',
  });
  expect(() => workload(dir, 'ts', '40')).toThrow('no function');
  expect(() => workload(dir, 'go', '40')).toThrow(`no file of ${dir}`);
  expect(() => workload(dir, 'rb', '40')).toThrow('no rules for reading a.rb');
  expect(() => workload(dir, 'gin|', '40')).toThrow("'gin|'");
  for (const names of ['0', '-1', 'many', '1.5'])
    expect(() => workload(dir, 'ts', names)).toThrow(`'${names}'`);
  expect(() => readSources(join(dir, 'gone'), /ts$/)).toThrow('git ls-files');
});
