import { expect, test } from 'bun:test';

import { callsAbout, inWords } from '../../bench/replay_calls.ts';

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
