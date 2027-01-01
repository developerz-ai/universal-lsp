import { expect, it } from 'bun:test';

import { lastWords, parseLiveHeap } from './live-heap.ts';

it('reads the line among what gdb prints, and nothing from a gdb that failed', () => {
  const line = 'live-heap used=157286400 area=283115520 waiting=1048576 left=2097152 segments=6';
  expect(parseLiveHeap(`Using host libthread_db library\n${line}\n`)).toEqual({
    usedMib: 150,
    areaMib: 270,
    waitingMib: 1,
    leftMib: 2,
  });
  expect(parseLiveHeap('No type named mi_segment_t.\n')).toBeNull();
  expect(parseLiveHeap('live-heap used=0 area=0 waiting=0 left=0 segments=0\n')).toBeNull();
});

it('says what gdb said when there is no number', () => {
  const out =
    'warning: 61 syscall_arch.h: No such file or directory\n' +
    'Error occurred in Python: No type named mi_segment_t.\n[Inferior 1 (process 7) detached]\n';
  expect(lastWords(out)).toBe('Error occurred in Python: No type named mi_segment_t.');
  expect(lastWords('[Inferior 1 (process 7) detached]\n\n')).toBe(
    '[Inferior 1 (process 7) detached]',
  );
  expect(lastWords('\n')).toBe('gdb said nothing');
});
