import { expect, it, spyOn } from 'bun:test';

import { cppCodeLines } from './cpp-code.ts';

const SOURCE = 'auto a = "x // y"; // gone\nauto b = R"(p\nq)"; /* and\nthis */ f(\'c\');';

it('keeps the literals or blanks them, line for line, and drops the comments', () => {
  expect(cppCodeLines(SOURCE)).toEqual([
    'auto a = "x // y"; ',
    'auto b = R"(p',
    'q)";  ',
    " f('c');",
  ]);
  expect(cppCodeLines(SOURCE, 'blank')).toEqual([
    'auto a = "      "; ',
    'auto b = R"( ',
    ' )";  ',
    " f(' ');",
  ]);
});

it('looks for the end of a comment in no more than the comment', () => {
  // A generated table has such a line. Counted, not timed: a slow machine is no quadratic loop.
  const text = '/*x*/'.repeat(1000);
  const { indexOf } = String.prototype;
  let searched = 0;
  const spy = spyOn(String.prototype, 'indexOf').mockImplementation(function (
    this: string,
    what: string,
    from = 0,
  ) {
    const at = indexOf.call(this, what, from);
    searched += (at < 0 ? this.length : at) - from;
    return at;
  });
  try {
    expect(cppCodeLines(text)).toEqual([' '.repeat(1000)]);
  } finally {
    spy.mockRestore();
  }
  expect(searched).toBeGreaterThan(0);
  expect(searched).toBeLessThanOrEqual(text.length);
});

it('reads a text once, however many guards ask', () => {
  expect(cppCodeLines(SOURCE)).toBe(cppCodeLines(`${SOURCE}`));
  expect(cppCodeLines(SOURCE, 'blank')).toBe(cppCodeLines(SOURCE, 'blank'));
});
