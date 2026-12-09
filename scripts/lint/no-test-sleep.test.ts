import { describe, expect, it } from 'bun:test';

import { fixture } from '../lib/fixture.ts';
import { ALLOWLIST, run } from './no-test-sleep.ts';

describe('no-test-sleep', () => {
  it('flags every sleep shape, one finding per line, with its line', async () => {
    const fx = await fixture({
      'tests/engine/a_test.cpp': [
        'std::this_thread::sleep_for(10ms);',
        'std::this_thread::sleep_until(t);',
        '::usleep(1000);',
        'nanosleep(&ts, nullptr);',
        'sleep(1);',
        '::poll(nullptr, 0, 100);',
        'Sleep(10);',
      ].join('\n'),
      'tests/graph-lite/b_test.cpp': 'std::this_thread::sleep_for(1s);\n',
      'tests/analysis/c.hpp': '    poll(NULL, 0, 5);\n',
      'graph-lite/tests/d_test.cpp': 'usleep(5);\n',
    });
    const where = (await run(fx.root)).map((f) => `${f.file}:${f.line}`).sort();
    expect(where).toEqual(
      [
        'tests/engine/a_test.cpp:1',
        'tests/engine/a_test.cpp:2',
        'tests/engine/a_test.cpp:3',
        'tests/engine/a_test.cpp:4',
        'tests/engine/a_test.cpp:5',
        'tests/engine/a_test.cpp:6',
        'tests/engine/a_test.cpp:7',
        'tests/graph-lite/b_test.cpp:1',
        'tests/analysis/c.hpp:1',
        'graph-lite/tests/d_test.cpp:1',
      ].sort(),
    );
    fx.dispose();
  });

  it('passes event waits, fake clocks, comments, members and code outside tests/', async () => {
    const fx = await fixture({
      'tests/engine/good_test.cpp': [
        '// std::this_thread::sleep_for(10ms) would make this flaky',
        'clock.advance(150ms);',
        'cv.wait_for(lock, 30s, [&] { return done; });',
        'future.wait_for(0s);',
        '::poll(fds.data(), fds.size(), 1000);',
        'scheduler.sleep(5);',
        'timer->sleep_ms(5);',
      ].join('\n'),
      'engine/src/daemon/shim.cpp': 'std::this_thread::sleep_for(connect_retry);\n',
    });
    expect(await run(fx.root)).toEqual([]);
    fx.dispose();
  });

  it('allowlists exact files, never a directory beside them', async () => {
    const allowed = Object.keys(ALLOWLIST);
    expect(allowed.length).toBeGreaterThan(0);
    const files: Record<string, string> = { 'tests/engine/daemon/other_test.cpp': 'sleep(1);\n' };
    for (const path of allowed) files[path] = 'sleep(1);\n';
    const fx = await fixture(files);
    const where = (await run(fx.root)).map((f) => f.file);
    expect(where).toEqual(['tests/engine/daemon/other_test.cpp']);
    fx.dispose();
  });

  it('every allowlisted file exists and still needs its entry', async () => {
    // A stale entry is a hole: the next sleep added to that file passes silently.
    for (const path of Object.keys(ALLOWLIST)) {
      const text = await Bun.file(`${import.meta.dir}/../../${path}`).text();
      expect(/sleep_for|sleep_until|poll\(nullptr/.test(text)).toBe(true);
    }
  });
});
