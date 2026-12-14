import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { rawReleases, run } from './raw-release.ts';

const calls = (text: string) => rawReleases(text).map(({ call }) => call);

describe('rawReleases', () => {
  it('flags each way of releasing by hand', () => {
    for (const [code, call] of [
      ['::close(fd);', 'close'],
      ['return close(fd);', 'close'],
      ['(void)::close(fd_);', 'close'],
      ['std::fclose(file);', 'fclose'],
      ['std::free(block);', 'free'],
      ['CloseHandle(h);', 'CloseHandle'],
      ['::LocalFree(sid);', 'LocalFree'],
      ['ts_tree_cursor_delete(&cursor);', 'ts_tree_cursor_delete'],
      ['sqlite3_finalize(s);', 'sqlite3_finalize'],
      ['delete node;', 'delete'],
      ['delete[] bytes;', 'delete'],
      ['mutex_.lock();', 'lock'],
      ['state->mutex.unlock();', 'unlock'],
      ['gate.lock_shared();', 'lock_shared'],
    ] as const)
      expect({ code, calls: calls(code) }).toEqual({ code, calls: [call] });
  });

  it('passes what only looks like one', () => {
    for (const code of [
      'stream.close(ignored);',
      'stream->close(ignored);',
      'void close(std::string_view uri);',
      'void Listener::close() {',
      'close();',
      'Owned(const Owned&) = delete;',
      'void operator delete(void* p) noexcept;',
      'if (auto self = weak.lock()) {',
      'const auto owner = weak_.lock();',
      'std::unique_lock lock(mutex_);\nlock.unlock();\nlock.lock();',
      'std::unique_lock<std::mutex> held{mutex_};\nheld.unlock();',
      '// then close(fd) and delete it',
      'log("cannot close(fd)");',
    ])
      expect({ code, calls: calls(code) }).toEqual({ code, calls: [] });
  });
});

describe('raw-release', () => {
  const site = 'void f(int fd) {\n    ::close(fd);\n}\n';
  const check = async (files: Record<string, string>, allowed: string[] = []) => {
    const fx = await fixture(files);
    try {
      const list = allowed.map((file) => ({ file, code: '::close(fd);', reason: 'test' }));
      return (await run(fx.root, list)).map(({ file, line }) => `${file}:${line}`);
    } finally {
      fx.dispose();
    }
  };

  it('reads the product, not its tests', async () => {
    expect(
      await check({
        'engine/src/a.cpp': site,
        'graph-lite/src/b.cpp': site,
        'graph-lite/tests/c.cpp': site,
        'tests/engine/d.cpp': site,
      }),
    ).toEqual(['engine/src/a.cpp:2', 'graph-lite/src/b.cpp:2']);
  });

  it('allows a pinned line in its file only, and reports a pin nothing matches', async () => {
    const files = { 'engine/src/a.cpp': site, 'engine/src/b.cpp': site };
    expect(await check(files, ['engine/src/a.cpp'])).toEqual(['engine/src/b.cpp:2']);
    expect(await check({ 'engine/src/a.cpp': '' }, ['engine/src/a.cpp'])).toEqual([
      'scripts/lint/raw-release-allowlist.ts:1',
    ]);
  });

  it('allows one line for each pin', async () => {
    const files = { 'engine/src/a.cpp': `${site}${site}` };
    expect(await check(files, ['engine/src/a.cpp'])).toEqual(['engine/src/a.cpp:5']);
    expect(await check(files, ['engine/src/a.cpp', 'engine/src/a.cpp'])).toEqual([]);
  });

  it('the real tree releases nothing by hand outside its owners', async () => {
    expect(await run()).toEqual([]);
  });
});
