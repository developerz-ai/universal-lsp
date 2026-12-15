/**
 * Every entry point graph-lite.h exports is bound by every binding, with the
 * same parameter widths, and called by its wrapper. A new export fails here
 * until all bindings carry it; a removed or re-typed one fails the same way.
 *
 *   bun test tests/graph-lite/bindings
 */
import { describe, expect, test } from 'bun:test';
import { mkdirSync, mkdtempSync, rmSync } from 'node:fs';
import { tmpdir } from 'node:os';
import { join, resolve } from 'node:path';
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

  test('an export declared in the umbrella header itself is found', async () => {
    const include = mkdtempSync(join(tmpdir(), 'graph-lite-abi-'));
    try {
      mkdirSync(join(include, 'graph-lite'));
      await Bun.write(
        join(include, 'graph-lite.h'),
        '#include "graph-lite/core.h"\nGRAPH_LITE_API int graph_lite_in_the_umbrella(void);\n',
      );
      await Bun.write(
        join(include, 'graph-lite/core.h'),
        'GRAPH_LITE_API void graph_lite_in_an_area(graph_lite_graph* g);\n',
      );
      expect((await readAbi(include)).map((fn) => fn.name)).toEqual([
        'graph_lite_in_the_umbrella',
        'graph_lite_in_an_area',
      ]);
    } finally {
      rmSync(include, { recursive: true, force: true });
    }
  });

  test('a directory with no public header is an error, not an empty ABI', async () => {
    const empty = mkdtempSync(join(tmpdir(), 'graph-lite-abi-'));
    try {
      expect(readAbi(empty)).rejects.toThrow(/no public header/);
    } finally {
      rmSync(empty, { recursive: true, force: true });
    }
  });

  test('a type with no width class is an error, not a guess', () => {
    expect(() => parseDeclarations('GRAPH_LITE_API long graph_lite_wide(short value);')).toThrow(
      /no width class/,
    );
  });
});

function binding(name: string) {
  const found = BINDINGS.find((candidate) => candidate.name === name);
  if (!found) throw new Error(`no binding named ${name}`);
  return found;
}

describe('the comparison', () => {
  const header = parseDeclarations(`
    GRAPH_LITE_API graph_lite_status graph_lite_one(graph_lite_graph* g, uint64_t n);
    GRAPH_LITE_API size_t graph_lite_two(const graph_lite_graph* g);
  `);
  const exact = new Map<string, Bound>([
    ['graph_lite_one', { returns: 'i32', params: ['ptr', 'u64'] }],
    ['graph_lite_two', { returns: 'usize', params: ['ptr'] }],
  ]);
  /** Real call sites of both entry points, in each wrapper's own idiom. */
  const calls: Record<string, string> = {
    python:
      'check(call("graph_lite_one", self, n), "graph_lite_one")\ncall("graph_lite_two", self)',
    ruby: 'GraphLite.call!(:graph_lite_one, self, n)\nABI.call(:graph_lite_two, self)',
    javascript: 'lib().graph_lite_one(this.pointer, n);\nlib().graph_lite_two(this.pointer);',
    rust: 'unsafe { sys::graph_lite_one(self.as_ptr(), n) };\nunsafe { sys::graph_lite_two(raw) }',
  };
  /** The same wrappers with the second call gone and only a comment naming it. */
  const mentions: Record<string, string> = {
    python:
      'call("graph_lite_one", self, n)\n# graph_lite_two(...) "graph_lite_two"\n"""call("graph_lite_two")"""',
    ruby: 'ABI.call(:graph_lite_one, self, n)\n# ABI.call(:graph_lite_two, self)\nx = 1 # :graph_lite_two',
    javascript:
      'lib().graph_lite_one(p, n);\n// lib().graph_lite_two(p)\n/* lib().graph_lite_two(p) */',
    rust: 'sys::graph_lite_one(p, n);\n// sys::graph_lite_two(p)\n/// sys::graph_lite_two(p)\n/* sys::graph_lite_two(p) */',
  };

  /** The second call gone, and only its error label left behind in code. */
  const labels: Record<string, string> = {
    python:
      'check(call("graph_lite_one", self, n), "graph_lite_one")\ncheck(status, "graph_lite_two")\nraise Error(7, "graph_lite_two", text)',
    ruby: 'GraphLite.call!(:graph_lite_one, self, n)\nGraphLite.check(status, "graph_lite_two")',
    javascript: "lib().graph_lite_one(p, n);\ncheck(status, 'graph_lite_two');",
    rust: 'sys::graph_lite_one(p, n);\ncheck(code, "graph_lite_two")',
  };
  /** Names reached through a table the wrapper dispatches from. */
  const tables: Record<string, string> = {
    python: 'SETTERS = {\n    bool: "graph_lite_one",\n}\n_next_name = "graph_lite_two"',
    ruby: 'SETTERS = { bool: :graph_lite_one }.freeze\nNEXT = :graph_lite_two',
  };

  for (const { name } of BINDINGS) {
    test(`${name}: real call sites match`, () => {
      expect(compare(binding(name), header, exact, calls[name] ?? '')).toEqual([]);
    });

    test(`${name}: an error label that names a call is not a call site`, () => {
      expect(compare(binding(name), header, exact, labels[name] ?? '')).toEqual([
        `${name}: graph_lite_two is declared but the wrapper never calls it`,
      ]);
    });

    test(`${name}: a comment that mentions a call is not a call site`, () => {
      expect(compare(binding(name), header, exact, mentions[name] ?? '')).toEqual([
        `${name}: graph_lite_two is declared but the wrapper never calls it`,
      ]);
    });
  }

  for (const [name, source] of Object.entries(tables)) {
    test(`${name}: a name in a dispatch table is a call site`, () => {
      expect(compare(binding(name), header, exact, source)).toEqual([]);
    });
  }

  test('a missing, a stale, a re-typed and an uncalled entry point are each reported', () => {
    const drifted = new Map<string, Bound>([
      ['graph_lite_one', { returns: 'i32', params: ['ptr', 'u32'] }],
      ['graph_lite_gone', { returns: 'void', params: [] }],
    ]);
    expect(compare(binding('rust'), header, drifted, '')).toEqual([
      'rust: graph_lite_one is bound as (ptr, u32) -> i32, the header says (ptr, u64) -> i32',
      'rust: graph_lite_one is declared but the wrapper never calls it',
      'rust: graph_lite_two is exported by graph-lite.h but not bound',
      'rust: graph_lite_gone is bound but graph-lite.h does not export it',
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

  test('a Rust alias takes its width from its own declaration', () => {
    const block = (id: string, tag: string) => `
      pub type graph_lite_id = ${id};
      pub type graph_lite_tag = ${tag};
      extern "C" {
          pub fn graph_lite_add(g: *mut graph_lite_graph, tag: graph_lite_tag) -> graph_lite_id;
      }
    `;
    const header = parseDeclarations(
      'GRAPH_LITE_API graph_lite_id graph_lite_add(graph_lite_graph* g, graph_lite_tag tag);',
    );
    const usage = 'sys::graph_lite_add(g, tag)';
    const audit = (id: string, tag: string) =>
      compare(binding('rust'), header, parseRust(block(id, tag)), usage);
    expect(audit('u64', 'u64')).toEqual([]);
    expect(audit('u32', 'u64')).toEqual([
      'rust: graph_lite_add is bound as (ptr, u64) -> u32, the header says (ptr, u64) -> u64',
    ]);
    expect(audit('u64', 'u32')).toEqual([
      'rust: graph_lite_add is bound as (ptr, u32) -> u64, the header says (ptr, u64) -> u64',
    ]);
    expect(() => parseRust('pub fn graph_lite_add(tag: graph_lite_tag);')).toThrow(
      /no width class/,
    );
  });
});

describe('every binding covers the whole ABI', () => {
  for (const binding of BINDINGS) {
    test(binding.name, async () => {
      expect(await audit(REPO_ROOT, binding, abi)).toEqual([]);
    });
  }
});
