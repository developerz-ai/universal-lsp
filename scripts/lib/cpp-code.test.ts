import { expect, it } from 'bun:test';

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

it('reads a text once, however many guards ask', () => {
  expect(cppCodeLines(SOURCE)).toBe(cppCodeLines(`${SOURCE}`));
  expect(cppCodeLines(SOURCE, 'blank')).toBe(cppCodeLines(SOURCE, 'blank'));
});
