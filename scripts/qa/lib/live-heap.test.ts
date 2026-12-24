import { expect, it } from 'bun:test';

import { parseLiveHeap } from './live-heap.ts';

it('reads the line among what gdb prints, and nothing from a gdb that failed', () => {
  const out = 'Using host libthread_db library\nlive-heap used=157286400 area=283115520 heaps=27\n';
  expect(parseLiveHeap(out)).toEqual({ usedMib: 150, areaMib: 270 });
  expect(parseLiveHeap('No symbol "_mi_heap_default" in current context.\n')).toBeNull();
  expect(parseLiveHeap('live-heap used=0 area=0 heaps=0\n')).toBeNull();
});
