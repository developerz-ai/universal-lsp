import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { run } from './iterator-ranges.ts';

async function flagged(...lines: string[]): Promise<string[]> {
  const fx = await fixture({ 'analysis/src/a.cpp': `${lines.join('\n')}\n` });
  return (await run(fx.root)).map((f) => `${f.line} ${/`.*`/.exec(f.message)?.[0]}`);
}

describe('iterator-ranges', () => {
  it('flags a search in a part of what it is compared with the end of', async () => {
    expect(
      await flagged(
        'bool behind(std::span<const int> other, int x) {',
        '    return std::ranges::find(other.subspan(1), x) != other.end();',
        '}',
        'bool dot(std::string_view text) {',
        "    return text.end() ==\n        std::find(text.substr(1).begin(), text.substr(1).end(), '.');",
        '}',
      ),
    ).toEqual([
      '2 `other.subspan(1)` and compares with the end of `other`',
      '6 `text.substr(1)` and compares with the end of `text`',
    ]);
  });

  it('flags it where a name holds what was found, in that function alone', async () => {
    expect(
      await flagged(
        'int f(std::span<const int> v) {',
        '    const auto at = std::ranges::lower_bound(v.first(3), 7);',
        '    return at == v.end() ? 0 : *at;',
        '}',
        'int g(const std::map<int, int>& m, std::span<const int> v) {',
        '    if (const auto at = std::ranges::find(v, 1); at != v.end()) return *at;',
        '    const auto at = m.find(1);',
        '    return at == m.end() ? 0 : at->second;',
        '}',
      ),
    ).toEqual(['2 `v.first(3)` and compares with the end of `v`']);
  });

  it('leaves one range alone, however the search is given it', async () => {
    expect(
      await flagged(
        'bool f(const std::vector<int>& v, const Rows& rows, int x) {',
        '    const auto behind = std::span(v).subspan(1);',
        '    const auto from = std::ranges::upper_bound(v, x);',
        '    const auto next = std::find_if(from, v.end(), odd);',
        '    const auto last = std::find(v.rbegin(), v.rend(), x);',
        '    const auto row = std::ranges::find_if(std::ranges::upper_bound(rows.all(), x),',
        '                                          rows.all().end(), odd);',
        '    // std::ranges::find(v.subspan(1), x) != v.end()',
        '    return std::ranges::find(behind, x) != behind.end() && next != v.end() &&',
        '           last != v.rend() && row != rows.all().end() &&',
        '           std::ranges::find(*rows.held, x) == rows.held->end() &&',
        '           std::ranges::find(rows.of[x], x, &Row::id) == rows.of[x].end();',
        '}',
      ),
    ).toEqual([]);
  });
});
