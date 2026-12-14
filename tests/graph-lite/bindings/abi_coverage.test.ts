/**
 * Every entry point graph-lite.h exports is bound by every binding, with the
 * same parameter widths, and called by its wrapper. A new export fails here
 * until all bindings carry it; a removed or re-typed one fails the same way.
 *
 *   bun test tests/graph-lite/bindings
 */
import { describe, expect, test } from 'bun:test';
import { resolve } from 'node:path';
import { audit, BINDINGS, type Bound, compare, parseRust } from './abi_bindings.ts';
import { parseDeclarations, readAbi } from './abi_header.ts';

const REPO_ROOT = resolve(import.meta.dir, '../../..');
const abi = await readAbi(`${REPO_ROOT}/graph-lite/include`);

describe('graph-lite.h', () => {
  test('exports are found across every area header', () => {
    const names = abi.map((fn) => fn.name);
    expect(new Set(names).size).toBe(names.length);
    for (const name of [
      'graph_lite_graph_create',
      'graph_lite_set_string',
      'graph_lite_traversal_open_filtered',
      'graph_lite_batch_apply',
      'graph_lite_save',
      'graph_lite_pagerank',
    ]) {
      expect(names).toContain(name);
    }
  });

  test('a declaration is read with its widths, whatever its layout', () => {
    const parsed = parseDeclarations(`
      #define GRAPH_LITE_API __attribute__((visibility("default")))
      /* GRAPH_LITE_API int graph_lite_in_a_comment(void); */
      GRAPH_LITE_API
      graph_lite_status graph_lite_get_string(const graph_lite_graph* g, graph_lite_kind kind,
                                              graph_lite_id id, const char* key, char* buf,
                                              size_t cap, size_t* len);
      GRAPH_LITE_API const char* graph_lite_version_string(void);
      GRAPH_LITE_API void graph_lite_graph_destroy(graph_lite_graph* g);
      GRAPH_LITE_API uint16_t graph_lite_format_version(void);
    `);
    expect(parsed.map((fn) => [fn.name, fn.returns, fn.params])).toEqual([
      ['graph_lite_get_string', 'i32', ['ptr', 'i32', 'u64', 'ptr', 'ptr', 'usize', 'ptr']],
      ['graph_lite_version_string', 'ptr', []],
      ['graph_lite_graph_destroy', 'void', ['ptr']],
      ['graph_lite_format_version', 'u16', []],
    ]);
  });

  test('a type with no width class is an error, not a guess', () => {
    expect(() => parseDeclarations('GRAPH_LITE_API long graph_lite_wide(short value);')).toThrow(
      /no width class/,
    );
  });
});

describe('the comparison', () => {
  const header = parseDeclarations(`
    GRAPH_LITE_API graph_lite_status graph_lite_one(graph_lite_graph* g, uint64_t n);
    GRAPH_LITE_API size_t graph_lite_two(const graph_lite_graph* g);
  `);
  const exact = new Map<string, Bound>([
    ['graph_lite_one', { returns: 'i32', params: ['ptr', 'u64'] }],
    ['graph_lite_two', { returns: 'usize', params: ['ptr'] }],
  ]);
  const calls = 'graph_lite_one(...) graph_lite_two(...)';

  test('a matching binding has no findings', () => {
    expect(compare('demo', header, exact, calls)).toEqual([]);
  });

  test('a missing, a stale, a re-typed and an uncalled entry point are each reported', () => {
    const drifted = new Map<string, Bound>([
      ['graph_lite_one', { returns: 'i32', params: ['ptr', 'u32'] }],
      ['graph_lite_gone', { returns: 'void', params: [] }],
    ]);
    expect(compare('demo', header, drifted, '')).toEqual([
      'demo: graph_lite_one is bound as (ptr, u32) -> i32, the header says (ptr, u64) -> i32',
      'demo: graph_lite_one is declared but the wrapper never calls it',
      'demo: graph_lite_two is exported by graph-lite.h but not bound',
      'demo: graph_lite_gone is bound but graph-lite.h does not export it',
    ]);
  });

  test('a Rust extern block is read across wrapped lines', () => {
    const bound = parseRust(`
      extern "C" {
          pub fn graph_lite_one(
              g: *mut graph_lite_graph,
              n: u64,
          ) -> c_int;
          pub fn graph_lite_two(g: *const graph_lite_graph) -> usize;
          pub fn graph_lite_three(c: *mut graph_lite_cursor);
      }
    `);
    expect(bound.get('graph_lite_one')).toEqual({ returns: 'i32', params: ['ptr', 'u64'] });
    expect(bound.get('graph_lite_two')).toEqual({ returns: 'usize', params: ['ptr'] });
    expect(bound.get('graph_lite_three')).toEqual({ returns: 'void', params: ['ptr'] });
  });
});

describe('every binding covers the whole ABI', () => {
  for (const binding of BINDINGS) {
    test(binding.name, async () => {
      expect(await audit(REPO_ROOT, binding, abi)).toEqual([]);
    });
  }
});
