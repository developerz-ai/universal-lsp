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

  it('takes a lock for its owner only in the scope that declares it', () => {
    const owner =
      'void f() {\n  std::unique_lock held(m);\n  if (x) {\n    held.unlock();\n  }\n}\n';
    const parameter = 'void h(std::unique_lock<std::mutex>& held, int n) {\n  held.unlock();\n}\n';
    const raw = 'void g(std::mutex& held) {\n  held.lock();\n}\n';
    const declared = 'void h(std::unique_lock<std::mutex>& held);\n';
    const lambda = 'T t([&] {\n  std::unique_lock held(m);\n  held.unlock();\n});\n';
    expect(calls(owner + parameter + lambda)).toEqual([]);
    for (const before of [owner, parameter, declared, lambda])
      expect(rawReleases(before + raw)).toEqual([
        { line: before.split('\n').length + 1, call: 'lock', code: 'held.lock();' },
      ]);
  });

  // #256: a condition's lock owns the whole statement, its `else` and an arm with no
  // braces included; once it is over, the name is no owner.
  it('takes a lock declared in a condition for the owner of the whole statement', () => {
    const raw = 'void g(std::mutex& held) {\n  held.lock();\n}\n';
    for (const owner of [
      'void f() {\n  if (std::unique_lock held(m); ok) {\n  } else {\n    held.unlock();\n  }\n}\n',
      'void f() {\n  if (std::unique_lock held(m); ok) {\n  } else if (x) {\n    held.unlock();\n  }\n}\n',
      'void f() {\n  if (std::unique_lock held(m); ok)\n    held.unlock();\n}\n',
      'void f() {\n  while (std::unique_lock held{m})\n    held.unlock();\n}\n',
      'void f() {\n  switch (std::unique_lock held(m); n) {\n  case 1:\n    held.unlock();\n  }\n}\n',
    ]) {
      expect({ owner, found: rawReleases(owner) }).toEqual({ owner, found: [] });
      expect(rawReleases(owner + raw)).toEqual([
        { line: owner.split('\n').length + 1, call: 'lock', code: 'held.lock();' },
      ]);
    }
  });

  // A condition's lock is over with its statement: a raw mutex of the same name, later in the
  // same function, is flagged. Each control statement with an init-statement alike.
  it('drops a condition lock when its statement ends, in the same function', () => {
    for (const statement of [
      'if (std::unique_lock held(other); ok) {}',
      'if (std::unique_lock held(other); ok) {\n  } else {\n    held.unlock();\n  }',
      'if (std::unique_lock held(other); ok)\n    held.unlock();',
      'if (std::unique_lock held(other); ok)\n    f();\n  else\n    held.unlock();',
      'while (std::unique_lock held{other}) {\n    held.unlock();\n  }',
      'for (std::unique_lock held(other); ok;) {\n    held.unlock();\n  }',
      'switch (std::unique_lock held(other); n) {\n  case 1:\n    held.unlock();\n  }',
    ]) {
      const text = `void g(std::mutex& held) {\n  ${statement}\n  held.lock();\n}\n`;
      expect({ text, found: rawReleases(text) }).toEqual({
        text,
        found: [{ line: text.split('\n').length - 2, call: 'lock', code: 'held.lock();' }],
      });
    }
  });

  // #256: a declaration over two lines kept every later line one line behind.
  it('keeps its lines when a lock is declared over two', () => {
    for (const declaration of [
      'std::unique_lock\n      held(m);',
      'std::unique_lock<\n      std::mutex> held(m);',
    ]) {
      const text = `void f() {\n  ${declaration}\n  { std::unique_lock inner(m);\n    inner.unlock(); }\n  held.unlock();\n}\n`;
      expect({ text, found: rawReleases(text) }).toEqual({ text, found: [] });
    }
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
