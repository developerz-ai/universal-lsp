//! Raw declarations of the graph-lite C ABI, one per entry point in
//! `graph-lite.h`. Use the `graph-lite` crate for a safe API.
//!
//! This file is checked against the header by
//! `tests/graph-lite/bindings/abi_coverage.test.ts`: every exported entry point
//! must be declared here with the same parameter widths, and nothing stale may
//! remain.

#![allow(non_camel_case_types)]

use std::ffi::{c_char, c_int};

pub type graph_lite_id = u64;
pub type graph_lite_tag = u64;

macro_rules! opaque {
    ($($name:ident),*) => {$(
        /// Opaque: only ever used behind a pointer the library hands out.
        #[repr(C)]
        pub struct $name {
            _private: [u8; 0],
        }
    )*};
}
opaque!(
    graph_lite_graph,
    graph_lite_cursor,
    graph_lite_traversal,
    graph_lite_filter,
    graph_lite_batch
);

pub const GRAPH_LITE_OK: c_int = 0;
pub const GRAPH_LITE_ERR_INVALID_ARGUMENT: c_int = 1;
pub const GRAPH_LITE_ERR_OUT_OF_MEMORY: c_int = 2;
pub const GRAPH_LITE_ERR_NOT_FOUND: c_int = 3;
pub const GRAPH_LITE_ERR_IO: c_int = 4;
pub const GRAPH_LITE_ERR_CORRUPT: c_int = 5;
pub const GRAPH_LITE_ERR_VERSION_MISMATCH: c_int = 6;
pub const GRAPH_LITE_ERR_BUFFER_TOO_SMALL: c_int = 7;
pub const GRAPH_LITE_ERR_END: c_int = 8;
pub const GRAPH_LITE_ERR_NO_PATH: c_int = 9;
pub const GRAPH_LITE_ERR_UNSUPPORTED: c_int = 10;
pub const GRAPH_LITE_ERR_READ_ONLY: c_int = 11;

extern "C" {
    pub fn graph_lite_pagerank(
        graph: *const graph_lite_graph,
        filter: *const graph_lite_filter,
        damping: f64,
        max_iterations: u32,
        tolerance: f64,
        seeds: *const graph_lite_id,
        seed_count: u64,
        ids: *mut graph_lite_id,
        scores: *mut f32,
        capacity: u64,
        out_count: *mut u64,
    ) -> c_int;
    pub fn graph_lite_scc(
        graph: *const graph_lite_graph,
        filter: *const graph_lite_filter,
        ids: *mut graph_lite_id,
        components: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
        out_components: *mut u64,
    ) -> c_int;
    pub fn graph_lite_wcc(
        graph: *const graph_lite_graph,
        filter: *const graph_lite_filter,
        ids: *mut graph_lite_id,
        components: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
        out_components: *mut u64,
    ) -> c_int;
    pub fn graph_lite_label_propagation(
        graph: *const graph_lite_graph,
        filter: *const graph_lite_filter,
        max_iterations: u32,
        ids: *mut graph_lite_id,
        labels: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
        out_communities: *mut u64,
    ) -> c_int;
    pub fn graph_lite_k_hop_count(
        graph: *const graph_lite_graph,
        filter: *const graph_lite_filter,
        direction: c_int,
        starts: *const graph_lite_id,
        start_count: u64,
        max_hops: u32,
        counts: *mut u64,
    ) -> c_int;
    pub fn graph_lite_snapshot(
        g: *const graph_lite_graph,
        out_ro: *mut *mut graph_lite_graph,
    ) -> c_int;
    pub fn graph_lite_reserve_node_ids(
        g: *mut graph_lite_graph,
        count: u64,
        out_first: *mut graph_lite_id,
    ) -> c_int;
    pub fn graph_lite_reserve_edge_ids(
        g: *mut graph_lite_graph,
        count: u64,
        out_first: *mut graph_lite_id,
    ) -> c_int;
    pub fn graph_lite_batch_create(out: *mut *mut graph_lite_batch) -> c_int;
    pub fn graph_lite_batch_destroy(b: *mut graph_lite_batch);
    pub fn graph_lite_batch_size(b: *const graph_lite_batch) -> u64;
    pub fn graph_lite_batch_add_node(
        b: *mut graph_lite_batch,
        id: graph_lite_id,
        tag: graph_lite_tag,
    ) -> c_int;
    pub fn graph_lite_batch_add_edge(
        b: *mut graph_lite_batch,
        id: graph_lite_id,
        from: graph_lite_id,
        to: graph_lite_id,
        tag: graph_lite_tag,
    ) -> c_int;
    pub fn graph_lite_batch_remove_node(b: *mut graph_lite_batch, id: graph_lite_id) -> c_int;
    pub fn graph_lite_batch_remove_edge(b: *mut graph_lite_batch, id: graph_lite_id) -> c_int;
    pub fn graph_lite_batch_set_int(
        b: *mut graph_lite_batch,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: i64,
    ) -> c_int;
    pub fn graph_lite_batch_set_double(
        b: *mut graph_lite_batch,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: f64,
    ) -> c_int;
    pub fn graph_lite_batch_set_bool(
        b: *mut graph_lite_batch,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: c_int,
    ) -> c_int;
    pub fn graph_lite_batch_set_string(
        b: *mut graph_lite_batch,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: *const c_char,
    ) -> c_int;
    pub fn graph_lite_batch_apply(
        g: *mut graph_lite_graph,
        b: *const graph_lite_batch,
        error_op: *mut u64,
    ) -> c_int;
    pub fn graph_lite_compaction_debt(g: *const graph_lite_graph, out_ratio: *mut f64) -> c_int;
    pub fn graph_lite_compact(g: *mut graph_lite_graph) -> c_int;
    pub fn graph_lite_version(major: *mut c_int, minor: *mut c_int, patch: *mut c_int);
    pub fn graph_lite_check_version(major: c_int, minor: c_int, patch: c_int) -> c_int;
    pub fn graph_lite_version_string() -> *const c_char;
    pub fn graph_lite_status_string(status: c_int) -> *const c_char;
    pub fn graph_lite_graph_create(out: *mut *mut graph_lite_graph) -> c_int;
    pub fn graph_lite_graph_destroy(g: *mut graph_lite_graph);
    pub fn graph_lite_add_node(
        g: *mut graph_lite_graph,
        tag: graph_lite_tag,
        out_id: *mut graph_lite_id,
    ) -> c_int;
    pub fn graph_lite_remove_node(g: *mut graph_lite_graph, id: graph_lite_id) -> c_int;
    pub fn graph_lite_node_tag(
        g: *const graph_lite_graph,
        id: graph_lite_id,
        out_tag: *mut graph_lite_tag,
    ) -> c_int;
    pub fn graph_lite_add_edge(
        g: *mut graph_lite_graph,
        from: graph_lite_id,
        to: graph_lite_id,
        tag: graph_lite_tag,
        out_id: *mut graph_lite_id,
    ) -> c_int;
    pub fn graph_lite_remove_edge(g: *mut graph_lite_graph, id: graph_lite_id) -> c_int;
    pub fn graph_lite_edge_info(
        g: *const graph_lite_graph,
        id: graph_lite_id,
        from: *mut graph_lite_id,
        to: *mut graph_lite_id,
        tag: *mut graph_lite_tag,
    ) -> c_int;
    pub fn graph_lite_node_count(g: *const graph_lite_graph) -> usize;
    pub fn graph_lite_edge_count(g: *const graph_lite_graph) -> usize;
    pub fn graph_lite_out_edges(
        g: *const graph_lite_graph,
        node: graph_lite_id,
        buf: *mut graph_lite_id,
        cap: usize,
        count: *mut usize,
    ) -> c_int;
    pub fn graph_lite_in_edges(
        g: *const graph_lite_graph,
        node: graph_lite_id,
        buf: *mut graph_lite_id,
        cap: usize,
        count: *mut usize,
    ) -> c_int;
    pub fn graph_lite_node_out_degree(
        graph: *const graph_lite_graph,
        id: graph_lite_id,
        out_degree: *mut u64,
    ) -> c_int;
    pub fn graph_lite_node_in_degree(
        graph: *const graph_lite_graph,
        id: graph_lite_id,
        out_degree: *mut u64,
    ) -> c_int;
    pub fn graph_lite_node_out_neighbors(
        graph: *const graph_lite_graph,
        id: graph_lite_id,
        buffer: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
    ) -> c_int;
    pub fn graph_lite_node_in_neighbors(
        graph: *const graph_lite_graph,
        id: graph_lite_id,
        buffer: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
    ) -> c_int;
    pub fn graph_lite_graph_memory_usage(
        graph: *const graph_lite_graph,
        out_bytes: *mut u64,
    ) -> c_int;
    pub fn graph_lite_format_version() -> u16;
    pub fn graph_lite_save(
        g: *const graph_lite_graph,
        path: *const c_char,
        error_offset: *mut u64,
    ) -> c_int;
    pub fn graph_lite_load(
        path: *const c_char,
        out: *mut *mut graph_lite_graph,
        error_offset: *mut u64,
    ) -> c_int;
    pub fn graph_lite_set_int(
        g: *mut graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: i64,
    ) -> c_int;
    pub fn graph_lite_set_double(
        g: *mut graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: f64,
    ) -> c_int;
    pub fn graph_lite_set_bool(
        g: *mut graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: c_int,
    ) -> c_int;
    pub fn graph_lite_set_string(
        g: *mut graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        value: *const c_char,
    ) -> c_int;
    pub fn graph_lite_property_kind(
        g: *const graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        out: *mut c_int,
    ) -> c_int;
    pub fn graph_lite_get_int(
        g: *const graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        out: *mut i64,
    ) -> c_int;
    pub fn graph_lite_get_double(
        g: *const graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        out: *mut f64,
    ) -> c_int;
    pub fn graph_lite_get_bool(
        g: *const graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        out: *mut c_int,
    ) -> c_int;
    pub fn graph_lite_get_string(
        g: *const graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
        buf: *mut c_char,
        cap: usize,
        len: *mut usize,
    ) -> c_int;
    pub fn graph_lite_remove_property(
        g: *mut graph_lite_graph,
        kind: c_int,
        id: graph_lite_id,
        key: *const c_char,
    ) -> c_int;
    pub fn graph_lite_cursor_open(
        g: *const graph_lite_graph,
        kind: c_int,
        node: graph_lite_id,
        out: *mut *mut graph_lite_cursor,
    ) -> c_int;
    pub fn graph_lite_cursor_next(c: *mut graph_lite_cursor, out_id: *mut graph_lite_id) -> c_int;
    pub fn graph_lite_cursor_drain(
        c: *mut graph_lite_cursor,
        buf: *mut graph_lite_id,
        cap: u64,
        count: *mut u64,
    ) -> c_int;
    pub fn graph_lite_cursor_destroy(c: *mut graph_lite_cursor);
    pub fn graph_lite_traversal_open(
        graph: *const graph_lite_graph,
        start: graph_lite_id,
        order: c_int,
        direction: c_int,
        filter_node_tag: c_int,
        node_tag: graph_lite_tag,
        filter_edge_tag: c_int,
        edge_tag: graph_lite_tag,
        max_depth: u64,
        max_results: u64,
        out: *mut *mut graph_lite_traversal,
    ) -> c_int;
    pub fn graph_lite_traversal_next(
        traversal: *mut graph_lite_traversal,
        out_id: *mut graph_lite_id,
    ) -> c_int;
    pub fn graph_lite_traversal_partial(
        traversal: *const graph_lite_traversal,
        out_partial: *mut c_int,
    ) -> c_int;
    pub fn graph_lite_traversal_destroy(traversal: *mut graph_lite_traversal);
    pub fn graph_lite_any_path(
        graph: *const graph_lite_graph,
        start: graph_lite_id,
        target: graph_lite_id,
        direction: c_int,
        filter_node_tag: c_int,
        node_tag: graph_lite_tag,
        filter_edge_tag: c_int,
        edge_tag: graph_lite_tag,
        buffer: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
    ) -> c_int;
    pub fn graph_lite_shortest_path(
        graph: *const graph_lite_graph,
        start: graph_lite_id,
        target: graph_lite_id,
        direction: c_int,
        filter_node_tag: c_int,
        node_tag: graph_lite_tag,
        filter_edge_tag: c_int,
        edge_tag: graph_lite_tag,
        buffer: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
    ) -> c_int;
    pub fn graph_lite_filter_create(out: *mut *mut graph_lite_filter) -> c_int;
    pub fn graph_lite_filter_destroy(filter: *mut graph_lite_filter);
    pub fn graph_lite_filter_add_node_tag(
        filter: *mut graph_lite_filter,
        tag: graph_lite_tag,
    ) -> c_int;
    pub fn graph_lite_filter_add_edge_tag(
        filter: *mut graph_lite_filter,
        tag: graph_lite_tag,
    ) -> c_int;
    pub fn graph_lite_traversal_open_filtered(
        graph: *const graph_lite_graph,
        start: graph_lite_id,
        order: c_int,
        direction: c_int,
        filter: *const graph_lite_filter,
        max_depth: u64,
        max_results: u64,
        out: *mut *mut graph_lite_traversal,
    ) -> c_int;
    pub fn graph_lite_shortest_path_filtered(
        graph: *const graph_lite_graph,
        start: graph_lite_id,
        target: graph_lite_id,
        direction: c_int,
        filter: *const graph_lite_filter,
        buffer: *mut graph_lite_id,
        capacity: u64,
        out_count: *mut u64,
    ) -> c_int;
}
