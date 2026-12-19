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

  it('recognizes owners in if initializers and multiline declarations', () => {
    expect(
      calls('void f() {\n std::unique_lock\n held(m);\n mutex.lock();\n held.unlock();\n}\n'),
    ).toEqual(['lock']);
    expect(
      calls('void f() {\n if (std::unique_lock held(m); ready()) {\n  held.unlock();\n }\n}\n'),
    ).toEqual([]);
    expect(calls('void f() {\n std::unique_lock\n held(m);\n held.unlock();\n}\n')).toEqual([]);
    expect(calls('void f() {\n std::unique_lock\n held(m);\n mutex.lock();\n}\n')).toEqual([
      'lock',
    ]);
    expect(
      calls(
        'void f() {\n std::unique_lock\n held(m);\n held.unlock();\n}\nvoid g() {\n mutex.lock();\n}\n\n',
      ),
    ).toEqual(['lock']);
    expect(
      calls(
        'void f() {\n std::unique_lock\n held(m);\n held.unlock();\n}\nvoid g() {\n mutex.lock();\n}\n',
      ),
    ).toEqual(['lock']);
  });

  it('keeps an if initializer in both branches but not after the statement', () => {
    const code = `void f() {
  if (std::unique_lock held(m); ready()) {
    std::unique_lock branch(other);
    held.unlock();
  } else {
    held.lock();
    branch.lock();
  }
  held.lock();
}`;
    expect(rawReleases(code)).toEqual([
      { line: 7, call: 'lock', code: 'branch.lock();' },
      { line: 9, call: 'lock', code: 'held.lock();' },
    ]);
  });

  it('flags a mutex shadowing an owner only inside its scope', () => {
    const code = `void f() {
  std::unique_lock held(m);
  held.unlock();
  {
    std::mutex held;
    held.lock();
    held.unlock();
  }
  held.lock();
}`;
    expect(rawReleases(code)).toEqual([
      { line: 6, call: 'lock', code: 'held.lock();' },
      { line: 7, call: 'unlock', code: 'held.unlock();' },
    ]);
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
