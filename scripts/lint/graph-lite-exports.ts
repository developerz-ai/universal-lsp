/**
 * The shared library hides implementation symbols; this guard keeps its explicit
 * C ABI export annotations limited to the declarations embedders may bind.
 */
import { readdir } from 'node:fs/promises';

import { REPO_ROOT } from '../lib/git.ts';
import { type Finding, lines } from '../lib/guard.ts';

/** The umbrella embedders include, and the per-area headers it pulls in. */
const UMBRELLA = 'graph-lite/include/graph-lite.h';
const SUB_HEADERS = 'graph-lite/include/graph-lite';

/** Every public C ABI entry point. Adding one is an audited ABI promise. */
const EXPORTED_FUNCTIONS = new Set([
  'graph_lite_version',
  'graph_lite_check_version',
  'graph_lite_version_string',
  'graph_lite_status_string',
  'graph_lite_graph_create',
  'graph_lite_graph_destroy',
  'graph_lite_add_node',
  'graph_lite_remove_node',
  'graph_lite_node_tag',
  'graph_lite_add_edge',
  'graph_lite_remove_edge',
  'graph_lite_edge_info',
  'graph_lite_node_count',
  'graph_lite_edge_count',
  'graph_lite_out_edges',
  'graph_lite_in_edges',
  'graph_lite_set_int',
  'graph_lite_set_double',
  'graph_lite_set_bool',
  'graph_lite_set_string',
  'graph_lite_property_kind',
  'graph_lite_get_int',
  'graph_lite_get_double',
  'graph_lite_get_bool',
  'graph_lite_get_string',
  'graph_lite_remove_property',
  'graph_lite_node_out_degree',
  'graph_lite_node_in_degree',
  'graph_lite_node_out_neighbors',
  'graph_lite_node_in_neighbors',
  'graph_lite_graph_memory_usage',
  'graph_lite_cursor_open',
  'graph_lite_cursor_next',
  'graph_lite_cursor_drain',
  'graph_lite_cursor_destroy',
  'graph_lite_traversal_open',
  'graph_lite_traversal_next',
  'graph_lite_traversal_partial',
  'graph_lite_traversal_destroy',
  'graph_lite_any_path',
  'graph_lite_shortest_path',
  'graph_lite_format_version',
  'graph_lite_save',
  'graph_lite_load',
  // graph-lite/batch.h — snapshots, reservation, batches, compaction (ADR 0008)
  'graph_lite_snapshot',
  'graph_lite_reserve_node_ids',
  'graph_lite_reserve_edge_ids',
  'graph_lite_batch_create',
  'graph_lite_batch_destroy',
  'graph_lite_batch_size',
  'graph_lite_batch_add_node',
  'graph_lite_batch_add_edge',
  'graph_lite_batch_remove_node',
  'graph_lite_batch_remove_edge',
  'graph_lite_batch_set_int',
  'graph_lite_batch_set_double',
  'graph_lite_batch_set_bool',
  'graph_lite_batch_set_string',
  'graph_lite_batch_apply',
  'graph_lite_compaction_debt',
  'graph_lite_compact',
  // graph-lite/walk.h — tag-set filters and the walks that take them
  'graph_lite_filter_create',
  'graph_lite_filter_destroy',
  'graph_lite_filter_add_node_tag',
  'graph_lite_filter_add_edge_tag',
  'graph_lite_traversal_open_filtered',
  'graph_lite_shortest_path_filtered',
  // graph-lite/algo.h — whole-graph algorithms
  'graph_lite_pagerank',
  'graph_lite_scc',
  'graph_lite_wcc',
  'graph_lite_label_propagation',
  'graph_lite_k_hop_count',
]);

const EXPORTED_DECLARATION = /\bGRAPH_LITE_API\s+[\s\S]*?\b(graph_lite_[a-z0-9_]+)\s*\(/g;

export const name = 'graph-lite-exports';
export const describe = 'graph-lite exports only its audited C ABI';

/**
 * Every public header: the umbrella first, then each sub-header by name. The
 * sub-header directory is required, and an error listing it propagates: a
 * guard that scanned only the umbrella would pass while builds include
 * unchecked headers.
 */
async function headers(root: string): Promise<string[]> {
  const names = await readdir(`${root}/${SUB_HEADERS}`);
  return [
    UMBRELLA,
    ...names
      .filter((n) => n.endsWith('.h'))
      .sort()
      .map((n) => `${SUB_HEADERS}/${n}`),
  ];
}

export async function run(root: string = REPO_ROOT): Promise<Finding[]> {
  const findings: Finding[] = [];
  for (const header of await headers(root)) findings.push(...(await scan(root, header)));
  return findings;
}

async function scan(root: string, header: string): Promise<Finding[]> {
  const source = (await lines(`${root}/${header}`)).join('\n');
  const findings: Finding[] = [];

  for (const match of source.matchAll(EXPORTED_DECLARATION)) {
    const functionName = match[1];
    if (!functionName || EXPORTED_FUNCTIONS.has(functionName)) continue;

    findings.push({
      file: header,
      line: source.slice(0, match.index).split('\n').length,
      message:
        `"${functionName}" is marked GRAPH_LITE_API but is absent from the audited C ABI ` +
        `allowlist. Remove the export annotation, or audit this new ABI promise and add it to ` +
        `scripts/lint/graph-lite-exports.ts.`,
    });
  }

  return findings;
}
